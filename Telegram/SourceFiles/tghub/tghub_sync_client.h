/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/timer.h"
#include "base/weak_ptr.h"
#include "mtproto/sender.h"
#include "tghub/tghub_ghost.h"
#include "tghub/tghub_hide_read.h"
#include "tghub/tghub_message_history_state.h"
#include "tghub/tghub_saving.h"
#include "tghub/tghub_sync_ghost.h"
#include "tghub/tghub_sync_host.h"
#include "tghub/tghub_sync_link.h"

#include <deque>

namespace TGHub::Exceptions {
struct Exception;
} // namespace TGHub::Exceptions

namespace Window {
class Controller;
} // namespace Window

// TGHub Sync of one account: between the engine and what this client keeps.
// docs/spec/sync-clients.md of the TGHub repository. Until there has been a
// link, it sends nothing and writes nothing.
namespace TGHub::Sync {

enum class Stage {
	Off,
	Creating,
	Joining,
	Connected,
	Leaving,
	Removed, // By another device, what is saved here stays.
	LogLost,
	Dishonest,
	Damaged,
};

// Something to be told on the Sync screen, the important ones also once in
// a box.
struct Notice {
	QString text;
	bool important = false;
	QByteArray key; // What it is about, as an encoded event.

	static auto Fields(auto &self) {
		return std::tie(self.text, self.important, self.key);
	}
	friend inline bool operator==(const Notice&, const Notice&) = default;
};

// Connecting another device, or this one to the others.
struct Pairing {
	std::optional<ShownCode> code;
	std::optional<Session> asks;
	std::optional<PairingFailure> failure;
	bool suspicious = false; // Too many failures: only if one insists.
	bool tooYoung = false; // This device may not connect others yet.
	bool waits = false; // For the other device.
	bool done = false;

	friend inline bool operator==(const Pairing&, const Pairing&) = default;
};

struct View {
	Stage stage = Stage::Off;
	HostStatus status;
	bool refused = false; // The proxy can't carry it.
	QString address;
	std::vector<Device> devices;
	std::vector<Notice> notices;
	Pairing pairing;
	bool uploads = true;
	bool downloads = true;
	std::optional<uint64> used;
	std::optional<Id> forked; // Whose records have come in two forms.
	bool cleanupPaused = false; // Until the person confirms the terms.
	int hidden = 0; // Records that only a disconnected device had.
	QStringList hiddenBy;
	bool needsInvite = false; // The server has refused the last one.

	// How long the server keeps what is saved, in days, zero is forever.
	int serverCopies = 0;
	int serverMedia = 0;

	friend inline bool operator==(const View&, const View&) = default;
};

class Client final
	: public MessageHistory::SyncPort
	, public base::has_weak_ptr {
public:
	explicit Client(not_null<Main::Session*> session);
	~Client();

	[[nodiscard]] const View &view() const;
	[[nodiscard]] rpl::producer<View> value() const;

	// Not for "server" links, unless another account of the same person is
	// on this server already.
	[[nodiscard]] bool canCreate(const Link &link) const;
	void create(const Link &link);
	void join(const Link &link, const QString &code);

	// The server is known already.
	[[nodiscard]] std::optional<Link> server() const;
	[[nodiscard]] bool canCreateAgain() const;

	// Another invitation instead of the one the server has refused. All that
	// is saved stays.
	[[nodiscard]] bool canReplaceInvite(const Link &link) const;
	void replaceInvite(const Link &link);

	void invite(bool insist = false);
	void approve(bool allowed);
	void stopPairing();
	void remove(
		const Id &device,
		std::optional<TimeId> since,
		Fn<void(Result)> done);
	// With "restore" what the others have erased is shown here again.
	void leave(bool restore);
	void leaveNow();
	void resume();

	void setUploads(bool enabled);
	void setDownloads(bool enabled);
	void requestUsage();
	void noticesSeen();
	[[nodiscard]] std::vector<MessageHistory::State::Gone> listHidden() const;
	void takeBack();
	void dropHidden();
	void keepOnServer();
	void confirmTerms();

	// What would be deleted here by leaving, unless it is restored.
	[[nodiscard]] int countErased() const;

	// Whether turning Ghost Mode off has to ask where.
	[[nodiscard]] bool othersConnected() const;
	void turnGhost(
		const Ghost::Settings &now,
		bool everywhere,
		bool bySwitch);

	// SyncPort.
	void record(Body &&body, Fn<void()> taken = nullptr) override;
	bool upload(const Target &target, bool again) override;
	void download(const File &file) override;
	bool downloadsItself() const override;
	bool holdsCleanup() const override;
	void archiveRead() override;

private:
	struct Applying {
		std::vector<Event> events;
		int index = 0;
		Fn<void(bool)> done;
	};
	struct Hashing;

	[[nodiscard]] MessageHistory::State *state() const;
	[[nodiscard]] bool passesSettings() const;
	[[nodiscard]] bool passesGhost() const;
	template <typename Method>
	void change(Method &&method);

	void startHost(std::optional<HostConfig::Server> server);
	void stopHost(bool erase);
	void connectTo(
		Stage stage,
		const Link &link,
		Fn<Command(Session)> command);
	void connected();
	void disconnected(Stage stage, bool left);
	void opened(const ClientValues &values);
	void withSession(Fn<void(std::optional<Session>)> done);
	void send(Command command, int attempt = 0, Fn<void()> taken = nullptr);
	void setFlag(const char *key, bool value);
	void updateRoute();
	void updateRefused();
	void statusChanged(const HostStatus &status);

	void apply(std::vector<Event> &&events, Fn<void(bool)> done);
	void applyNext(std::shared_ptr<Applying> applying);
	void apply(const Event &event);
	void applyDownloaded(const File &file, Fn<void(bool)> done);
	void applyMerged(const Body &body);
	void applyGone(const Gone &gone);
	void applySetting(const Setting &setting);
	void applySaving(SavingKey key, uint32 value);
	void applyGhost(GhostKey key, uint32 value, bool same);
	void applyException(const ChatException &chat, uint32 value);
	void applyStop(const Stop &stop);
	void applyWarning(const Warning &warning);
	void applyRecovery(const Recovery &recovery);
	void applyDevices(const std::vector<Device> &devices);

	void savingChanged(const Saving::Settings &now);
	void ghostChanged(const Ghost::Settings &now);
	void passGhost(const GhostPassed &passed);
	void ghostWaits(Fn<void(GhostTurnedOff&)> method);
	void showGhostOff();
	void keepGhost(Ghost::Options off);
	[[nodiscard]] Window::Controller *openWindow() const;
	void exceptionsChanged();
	void passSettings();
	void set(SettingKey key, uint32 value);
	void showAll();

	void startPassing(TimeId since);
	void passMore();
	void waitSeen(const HideRead::SeenTill &seen);
	void passSeen();
	void passMarks();
	void setSeenKnown(PeerId peer, ::MsgId root, ::MsgId till);
	void saveSeenKnown(PeerId peer, ::MsgId root);
	[[nodiscard]] ::MsgId seenKnown(PeerId peer, ::MsgId root) const;
	void startHashing();
	void hashMore(std::shared_ptr<Hashing> hashing);
	void hashingDone(std::shared_ptr<Hashing> hashing, bool good);

	void notify(Notice &&notice, bool repeated = false);
	void saveNotices();
	void forgetNotices(const Id &device);
	void showOnce(const Notice &notice);
	void showImportant();
	void updateHidden();
	void updateTerms();
	void setNeedsInvite(bool needs);
	[[nodiscard]] QString deviceName(const Id &id) const;
	[[nodiscard]] QStringList deviceNames(const std::vector<Id> &ids) const;

	const not_null<Main::Session*> _session;
	const QString _folder;
	MTP::Sender _api;
	rpl::variable<View> _view;
	std::unique_ptr<Host> _host;
	int _hostIndex = 0; // What comes from an earlier one is dropped.
	bool _opened = false;
	std::optional<Hash> _server;
	std::optional<Hash> _member;
	bool _hiddenChanged = false;

	Saving::Settings _saving;
	Ghost::Settings _ghost;
	GhostTurnedOff _ghostOff;
	base::Timer _ghostOffTimer;
	bool _catchesUp = false; // Just connected, not everything has come yet.
	bool _appActive = false;
	std::vector<Exceptions::Exception> _exceptions;
	std::vector<Setting> _told; // Settings of the other devices.
	TimeId _holdsCleanupTill = 0;
	bool _leaveRestores = false;
	bool _showing = false;
	bool _showAgain = false;
	bool _repairs = false;
	bool _repaired = false;
	base::Timer _showTimer;

	// What was saved before, a chat after another.
	TimeId _passed = 0;
	TimeId _passStarted = 0;
	int _passIndex = 0;
	std::deque<PeerId> _passChats;
	PeerId _passPeer = 0;
	std::deque<MessageHistory::State::Own> _passOwn;
	bool _passing = false;
	bool _passWaits = false;
	base::Timer _passTimer;

	struct ToUpload {
		Target target;
		bool again = false;
	};
	std::deque<ToUpload> _uploads;
	std::shared_ptr<Hashing> _hashing;

	base::flat_map<std::pair<PeerId, ::MsgId>, Seen> _seen;
	base::Timer _seenTimer;
	crl::time _seenTill = 0; // While it moves on, it waits till this.

	// What was passed on or has come, a mark is passed on only if it is later.
	base::flat_map<std::pair<PeerId, ::MsgId>, ::MsgId> _seenKnown;
	bool _marksReady = false; // All that has come before is among them.

	std::vector<Notice> _unseen; // Kept on the disk, they come once.
	std::vector<Notice> _important; // To be shown in a box.
	base::flat_set<QByteArray> _noticed; // Were shown in one.

	rpl::lifetime _lifetime;

};

void Start(not_null<Main::Session*> session);
[[nodiscard]] Client *Lookup(not_null<Main::Session*> session);

} // namespace TGHub::Sync
