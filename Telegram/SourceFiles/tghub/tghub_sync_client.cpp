/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_client.h"

#include "api/api_updates.h"
#include "base/unixtime.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "data/data_msg_id.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "tghub/tghub_exceptions.h"
#include "tghub/tghub_hide_read.h"
#include "tghub/tghub_sync.h"
#include "tghub/tghub_sync_lang.h"
#include "tghub/tghub_sync_translate.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/show.h"
#include "ui/text/text_utilities.h"
#include "ui/toast/toast.h"
#include "window/main_window.h"
#include "window/window_controller.h"
#include "window/window_separate_id.h"

#include <QtCore/QCryptographicHash>

namespace TGHub::Sync {
namespace {

// Values of the client in the file of the host.
constexpr auto kStageKey = "stage";
constexpr auto kDevicesKey = "devices";
constexpr auto kMemberKey = "member";
constexpr auto kPassedKey = "passed";
constexpr auto kCatchesUpKey = "catches";
constexpr auto kRepairedKey = "repaired";
constexpr auto kSeenPrefix = "seen:";
constexpr auto kGhostOffKey = "ghostoff";
constexpr auto kUploadsKey = "uploads";
constexpr auto kDownloadsKey = "downloads";
constexpr auto kHoldKey = "hold";
constexpr auto kToldKey = "told";
constexpr auto kNoticedKey = "noticed";
constexpr auto kNoticesKey = "notices";
constexpr auto kInviteKey = "invite";

// Everything was asked for once. Before "2" the marks that came were not
// written down, so they could not be told from those made here.
const auto kRepaired = QByteArray("2");

const auto kStageCreate = QByteArray("create");
const auto kStageJoin = QByteArray("join");
const auto kStageConnected = QByteArray("connected");
const auto kStageLeave = QByteArray("leave");
const auto kStageRestore = QByteArray("restore"); // As leave(true).
const auto kStageBroken = QByteArray("broken");

constexpr auto kAttempts = 3;
constexpr auto kPassPortion = 50;
constexpr auto kPassLimit = uint32(2000);
constexpr auto kPassPause = crl::time(5000);
constexpr auto kPassRetry = crl::time(60 * 1000);
constexpr auto kSeenDelay = crl::time(500);
constexpr auto kSeenLimit = crl::time(2000);
constexpr auto kShowDelay = crl::time(1000);
constexpr auto kGhostOffDelay = crl::time(1000);
constexpr auto kGhostOffShown = crl::time(15000);
constexpr auto kHoldCleanup = TimeId(7 * 24 * 60 * 60);
constexpr auto kSharedFlags = 17; // Saving::Flag up to "Bots".
constexpr auto kMaxRetention = uint32(100 * 366);

constexpr auto kGhostKeys = std::array{
	GhostKey::Read,
	GhostKey::Stories,
	GhostKey::Online,
	GhostKey::Typing,
	GhostKey::Offline,
	GhostKey::ReadAfterAction,
	GhostKey::Scheduled,
	GhostKey::Silent,
	GhostKey::SuggestStories,
};

using ExceptionKind = Exceptions::Kind;
using Exceptions::Choice;

[[nodiscard]] auto &Clients() {
	static auto Result = base::flat_map<
		not_null<Main::Session*>,
		std::unique_ptr<Client>>();
	return Result;
}

[[nodiscard]] Route CurrentRoute() {
	const auto &proxy = Core::App().settings().proxy();
	if (proxy.isEnabled()) {
		using Type = MTP::ProxyData::Type;
		const auto selected = proxy.selected();
		if (selected.type == Type::Socks5 || selected.type == Type::Http) {
			return {
				Route::Type::Proxy,
				MTP::ToNetworkProxy(MTP::ToDirectIpProxy(selected)),
			};
		}
		return { Route::Type::Refused };
	} else if (proxy.isSystem()) {
		return { Route::Type::Proxy, QNetworkProxy::DefaultProxy };
	}
	return { Route::Type::Direct };
}

[[nodiscard]] Ghost::Option OptionOf(GhostKey key) {
	switch (key) {
	case GhostKey::Read: return Ghost::Option::DontReadMessages;
	case GhostKey::Stories: return Ghost::Option::DontReadStories;
	case GhostKey::Online: return Ghost::Option::DontSendOnline;
	case GhostKey::Typing: return Ghost::Option::DontSendTyping;
	case GhostKey::Offline: return Ghost::Option::SendOfflineAfterOnline;
	}
	return Ghost::Option();
}

// Whether it is one of the options of the "Ghost Mode" switch.
[[nodiscard]] bool OfSwitch(GhostKey key) {
	return OptionOf(key) != Ghost::Option();
}

[[nodiscard]] Ghost::Options GhostOptionsFrom(const QByteArray &bytes) {
	const auto value = bytes.toUInt();
	auto result = Ghost::Options();
	for (const auto option : Ghost::kAllOptions) {
		if (value & uint32(option)) {
			result |= option;
		}
	}
	return result;
}

[[nodiscard]] uint32 GhostValue(const Ghost::Settings &from, GhostKey key) {
	switch (key) {
	case GhostKey::ReadAfterAction: return from.readAfterAction ? 1 : 0;
	case GhostKey::Scheduled: return from.useScheduledMessages ? 1 : 0;
	case GhostKey::Silent: return uint32(from.sendWithoutSound);
	case GhostKey::SuggestStories: return from.suggestForStories ? 1 : 0;
	}
	return (from.options & OptionOf(key)) ? 1 : 0;
}

void SetGhostValue(Ghost::Settings &to, GhostKey key, uint32 value) {
	switch (key) {
	case GhostKey::ReadAfterAction:
		to.readAfterAction = (value != 0);
		return;
	case GhostKey::Scheduled:
		to.useScheduledMessages = (value != 0);
		if (value) {
			to.readAfterAction = false;
		}
		return;
	case GhostKey::Silent:
		to.sendWithoutSound = Ghost::SendWithoutSound(value);
		return;
	case GhostKey::SuggestStories:
		to.suggestForStories = (value != 0);
		return;
	}
	if (value) {
		to.options |= OptionOf(key);
	} else {
		to.options &= ~Ghost::Options(OptionOf(key));
	}
}

[[nodiscard]] bool MorePrivate(GhostKey key, uint32 value, uint32 than) {
	return (key == GhostKey::ReadAfterAction)
		? (value < than)
		: (value > than);
}

[[nodiscard]] bool MorePrivate(Choice value, Choice than) {
	const auto rank = [](Choice choice) {
		return (choice == Choice::Never)
			? 2
			: (choice == Choice::Default)
			? 1
			: 0;
	};
	return rank(value) > rank(than);
}

[[nodiscard]] std::optional<Saving::Kind> RetentionOf(SavingKey key) {
	switch (key) {
	case SavingKey::KeepPrivate: return Saving::Kind::Private;
	case SavingKey::KeepGroups: return Saving::Kind::Groups;
	case SavingKey::KeepChannels: return Saving::Kind::Channels;
	}
	return std::nullopt;
}

[[nodiscard]] std::vector<SavingKey> SharedSavingKeys() {
	auto result = std::vector<SavingKey>();
	for (auto i = 0; i != kSharedFlags; ++i) {
		result.push_back(SavingKey(i));
	}
	result.push_back(SavingKey::KeepPrivate);
	result.push_back(SavingKey::KeepGroups);
	result.push_back(SavingKey::KeepChannels);
	return result;
}

[[nodiscard]] uint32 SavingValue(const Saving::Settings &from, SavingKey key) {
	if (const auto kind = RetentionOf(key)) {
		return uint32(from.retention(*kind));
	}
	return (from.flags & Saving::Flag(1U << int(key))) ? 1 : 0;
}

[[nodiscard]] bool Shorter(int days, int than) {
	return days && (!than || days < than);
}

// Something that wasn't taken from the other devices may be wanted now.
[[nodiscard]] bool SavesMore(
		const Saving::Settings &now,
		const Saving::Settings &was) {
	return (now.flags & ~was.flags)
		|| ranges::any_of(Saving::kKinds, [&](Saving::Kind kind) {
			return Shorter(was.retention(kind), now.retention(kind));
		});
}

[[nodiscard]] QByteArray BytesOf(const Hash &value) {
	return QByteArray(
		reinterpret_cast<const char*>(value.data()),
		value.size());
}

[[nodiscard]] std::optional<Hash> HashFrom(const QByteArray &bytes) {
	auto result = Hash();
	if (bytes.size() != qsizetype(result.size())) {
		return std::nullopt;
	}
	memcpy(result.data(), bytes.constData(), result.size());
	return result;
}

[[nodiscard]] QString Replaced(
		SyncPhrase phrase,
		const QString &device,
		const QString &other = QString()) {
	auto result = TGHub::Text(phrase);
	const auto at = result.indexOf(u"{device}"_q);
	const auto other_at = result.indexOf(u"{other}"_q);
	// The names are of the devices' own choice, with anything in them.
	const auto put = [&](int index, int length, const QString &name) {
		if (index >= 0) {
			result.replace(index, length, name);
		}
	};
	if (other_at > at) {
		put(other_at, 7, other);
		put(at, 8, device);
	} else {
		put(at, 8, device);
		put(other_at, 7, other);
	}
	return result;
}

} // namespace

struct Client::Hashing {
	ToUpload what;
	int64 size = 0;
	int64 offset = 0;
	QCryptographicHash hash = QCryptographicHash(QCryptographicHash::Sha256);
};

Client::Client(not_null<Main::Session*> session)
: _session(session)
, _folder(session->local().basePath() + u"tghub/sync/"_q)
, _api(&session->mtp())
, _saving(Saving::Get(session))
, _ghost(Ghost::Get(session))
, _ghostOffTimer([=] { showGhostOff(); })
, _exceptions(Exceptions::All(session))
, _showTimer([=] { showAll(); })
, _passTimer([=] { passMore(); })
, _seenTimer([=] { passSeen(); }) {
	if (Host::Exist(_folder)) {
		// What is saved until its rows are read waits in its queue.
		change([](View &view) { view.stage = Stage::Connected; });
		state()->setSync(this);
		startHost(std::nullopt);
		_host->listen(true);
	}

	rpl::merge(
		Core::App().proxyChanges() | rpl::to_empty,
		Core::App().settings().proxy().connectionTypeChanges()
	) | rpl::on_next([=] {
		updateRoute();
	}, _lifetime);

	Saving::Value(
		session
	) | rpl::on_next([=](const Saving::Settings &now) {
		savingChanged(now);
	}, _lifetime);
	Ghost::Value(
		session
	) | rpl::on_next([=](const Ghost::Settings &now) {
		ghostChanged(now);
	}, _lifetime);
	Exceptions::Changes(
	) | rpl::filter([=](not_null<Main::Session*> changed) {
		return (changed == _session);
	}) | rpl::on_next([=] {
		exceptionsChanged();
	}, _lifetime);

	HideRead::SeenNew(
		session
	) | rpl::on_next([=](const HideRead::SeenTill &seen) {
		if (view().stage != Stage::Connected
			|| !Travels(seen.peer, _session->userId())) {
			return; // See passMarks().
		}
		waitSeen(seen);
		const auto now = crl::now();
		if (!_seenTimer.isActive()) {
			_seenTill = now + kSeenLimit;
		}
		_seenTimer.callOnce(
			std::clamp(_seenTill - now, crl::time(1), kSeenDelay));
	}, _lifetime);

	session->data().chatsListLoadedEvents(
	) | rpl::on_next([=] {
		passMarks(); // More dates are known.
	}, _lifetime);

	Core::App().appDeactivatedValue(
	) | rpl::on_next([=](bool deactivated) {
		_appActive = !deactivated;
		if (deactivated) {
			passSeen();
		} else {
			showImportant();
			_ghostOffTimer.callOnce(kGhostOffDelay);
		}
	}, _lifetime);
	Core::App().passcodeLockChanges(
	) | rpl::on_next([=] {
		showImportant();
		_ghostOffTimer.callOnce(kGhostOffDelay);
	}, _lifetime);
	rpl::merge(
		Core::App().domain().activeSessionChanges() | rpl::to_empty,
		session->updates().isIdleValue() | rpl::to_empty
	) | rpl::on_next([=] {
		_ghostOffTimer.callOnce(kGhostOffDelay);
	}, _lifetime);
}

Client::~Client() {
	passSeen();
	if (const auto state = this->state()) {
		state->setSync(nullptr);
	}
}

const View &Client::view() const {
	return _view.current();
}

rpl::producer<View> Client::value() const {
	return _view.value();
}

MessageHistory::State *Client::state() const {
	return MessageHistory::Lookup(_session);
}

template <typename Method>
void Client::change(Method &&method) {
	auto copy = _view.current();
	method(copy);
	_view = std::move(copy);
}

// ----------------------------------------------------------------- the host

void Client::startHost(std::optional<HostConfig::Server> server) {
	const auto index = ++_hostIndex;
	const auto weak = base::make_weak(this);
	const auto pass = [=](auto &&callback) {
		crl::on_main(weak, [=, callback = std::move(callback)]() mutable {
			if (_hostIndex == index) {
				callback();
			}
		});
	};
	const auto route = CurrentRoute();
	change([&](View &view) {
		view.status = HostStatus();
		if (server) {
			view.address = server->address;
		}
	});
	updateRefused();
	if (server) {
		_server = server->key;
	}
	_host = std::make_unique<Host>(HostConfig{
		.folder = _folder,
		.key = _session->local().cacheKey(),
		.user = uint64(_session->userId().bare),
		.now = [] { return uint64(base::unixtime::now()) * 1000; },
		.route = route,
		.server = std::move(server),
	}, HostDelegate{
		.opened = [=](const ClientValues &values) {
			pass([=] { opened(values); });
		},
		.events = [=](
				std::vector<Event> events,
				std::function<void(bool)> done) {
			pass([=, events = std::move(events)]() mutable {
				apply(std::move(events), done);
			});
		},
		.read = [=](
				ReadPart part,
				std::function<void(std::optional<QByteArray>)> done) {
			pass([=] {
				const auto state = this->state();
				if (state && part.upload) {
					state->syncFileRead(
						*part.upload,
						int64(part.offset),
						int(part.length),
						done);
				} else {
					done(std::nullopt);
				}
			});
		},
		.status = [=](const HostStatus &status) {
			pass([=] { statusChanged(status); });
		},
	});
}

void Client::stopHost(bool erase) {
	++_hostIndex;
	_host = nullptr;
	_hashing = nullptr;
	_uploads.clear();
	_seen.clear();
	_seenKnown.clear();
	_marksReady = false;
	_seenTimer.cancel();
	_showTimer.cancel();
	_passTimer.cancel();
	_passChats.clear();
	_passOwn.clear();
	_passing = _passWaits = _showing = _showAgain = _opened = false;
	_repairs = _repaired = false;
	_hiddenChanged = false;
	_passed = 0;
	_catchesUp = false;
	_ghostOff = GhostTurnedOff();
	_leaveRestores = false;
	if (erase) {
		_member = std::nullopt;
		_server = std::nullopt;
		Host::Erase(_folder);
		_told.clear();
		_noticed.clear();
		_unseen.clear();
		_holdsCleanupTill = 0;
	}
}

void Client::opened(const ClientValues &values) {
	const auto get = [&](const char *key) -> const QByteArray* {
		const auto i = values.find(QByteArray(key));
		return (i != end(values)) ? &i->second : nullptr;
	};
	if (const auto server = get(kServerValue)) {
		_server = HashFrom(*server);
	}
	if (const auto member = get(kMemberKey)) {
		_member = HashFrom(*member);
	}
	if (const auto hold = get(kHoldKey)) {
		_holdsCleanupTill = hold->toInt();
	}
	if (const auto told = get(kToldKey)) {
		_told = Decode<std::vector<Setting>>(*told).value_or(
			std::vector<Setting>());
	}
	if (const auto noticed = get(kNoticedKey)) {
		const auto list = Decode<std::vector<QByteArray>>(
			*noticed).value_or(std::vector<QByteArray>());
		_noticed = base::flat_set<QByteArray>(begin(list), end(list));
	}
	if (const auto notices = get(kNoticesKey)) {
		_unseen = Decode<std::vector<Notice>>(*notices).value_or(
			std::vector<Notice>());
	}
	change([&](View &view) {
		if (const auto address = get(kAddressValue)) {
			view.address = QString::fromUtf8(*address);
		}
		if (const auto devices = get(kDevicesKey)) {
			view.devices = Decode<std::vector<Device>>(*devices).value_or(
				std::vector<Device>());
		}
		if (const auto uploads = get(kUploadsKey)) {
			view.uploads = (*uploads == "1");
		}
		if (const auto downloads = get(kDownloadsKey)) {
			view.downloads = (*downloads == "1");
		}
		view.needsInvite = (get(kInviteKey) != nullptr);
		for (const auto &notice : _unseen) {
			if (!ranges::contains(view.notices, notice.key, &Notice::key)) {
				view.notices.push_back(notice);
			}
		}
	});
	updateTerms();
	updateRefused();
	for (const auto &notice : _unseen) {
		if (notice.important) {
			showOnce(notice);
		}
	}

	for (const auto &[key, value] : values) {
		if (key.startsWith(kSeenPrefix)) {
			const auto parts = key.split(':');
			const auto peer = (parts.size() == 3)
				? DeserializePeerId(parts[1].toULongLong())
				: PeerId();
			if (peer) {
				auto &known = _seenKnown[{
					peer,
					::MsgId(parts[2].toLongLong()),
				}];
				known = std::max(known, ::MsgId(value.toLongLong()));
			}
		}
	}
	if (const auto passed = get(kPassedKey)) {
		_passed = passed->toInt();
	}
	_catchesUp = (get(kCatchesUpKey) != nullptr);
	if (const auto off = get(kGhostOffKey)) {
		_ghostOff = GhostTurnedOff(GhostOptionsFrom(*off));
		_ghostOffTimer.callOnce(kGhostOffDelay);
	}
	_opened = true;
	const auto again = base::take(_showAgain);
	if (base::take(_showing) || again) {
		_showTimer.callOnce(kShowDelay); // The rest of it won't come.
	}

	const auto stage = get(kStageKey);
	const auto begins = !stage || (*stage == kStageJoin);
	const auto member = ranges::any_of(view().devices, [](const Device &e) {
		return e.current && e.connected;
	});
	if (begins && view().stage != Stage::Connected) {
		return;
	} else if (begins && !member) {
		// It was closed before anything was asked of the server, or before
		// the other device has answered: the code is good only once. All that
		// is saved stays as it was before.
		change([](View &view) { view.stage = Stage::Joining; });
		leaveNow();
		return;
	} else if (begins) {
		// It was connected, only that wasn't written.
		_host->setValue(kStageKey, kStageConnected);
		_catchesUp = true;
		_host->setValue(kCatchesUpKey, QByteArray("1"));
		state()->syncBegan();
	} else if (*stage == kStageCreate) {
		state()->setSync(nullptr);
		change([](View &view) { view.stage = Stage::Creating; });
		return;
	}
	if (stage && *stage == kStageBroken) {
		disconnected(Stage::Damaged, false);
		return;
	} else if (stage
		&& (*stage == kStageLeave || *stage == kStageRestore)) {
		_leaveRestores = (*stage == kStageRestore);
		change([](View &view) { view.stage = Stage::Leaving; });
	}
	_host->uploads(view().uploads);
	if (const auto stopped = get(kStopValue)) {
		if (const auto stop = Decode<Stop>(*stopped)) {
			applyStop(*stop);
		}
	}
	if (view().stage == Stage::Connected) {
		updateHidden();
		savingChanged(Saving::Get(_session));
		ghostChanged(Ghost::Get(_session));
		exceptionsChanged();
		startPassing(_passed);
		const auto repaired = get(kRepairedKey);
		if (repaired && *repaired == kRepaired) {
			_marksReady = true;
			passMarks();
		} else {
			// Once: what was passed on before it was saved here may have been
			// lost here, and a start doesn't bring it again.
			_repairs = true;
			_showTimer.callOnce(kShowDelay);
		}
	}
}

void Client::statusChanged(const HostStatus &status) {
	change([&](View &view) { view.status = status; });
	if (status.state == HostStatus::State::Damaged) {
		disconnected(Stage::Damaged, false);
	} else if (_passing
		&& !_passWaits
		&& !_passTimer.isActive()
		&& status.queued < kPassLimit) {
		passMore();
	}
}

void Client::updateRoute() {
	updateRefused();
	if (_host) {
		_host->setRoute(CurrentRoute());
	}
}

void Client::updateRefused() {
	change([](View &view) {
		const auto route = RouteTo(view.address, CurrentRoute());
		view.refused = (route.type == Route::Type::Refused);
	});
}

void Client::send(Command command, int attempt, Fn<void()> taken) {
	if (!_host) {
		return;
	}
	const auto weak = base::make_weak(this);
	const auto index = _hostIndex;
	_host->call(command, [=](Result result) {
		if (result == TGSYNC_OK && !taken) {
			return;
		}
		crl::on_main(weak, [=] {
			if (_hostIndex != index) {
				return;
			} else if (result == TGSYNC_OK) {
				taken();
			} else if (result == TGSYNC_BROKEN && attempt + 1 < kAttempts) {
				send(command, attempt + 1, taken);
			}
		});
	}, taken != nullptr);
}

void Client::setFlag(const char *key, bool value) {
	if (_host) {
		_host->setValue(key, value ? QByteArray("1") : QByteArray("0"));
	}
}

// --------------------------------------------------------------- connecting

std::optional<Link> Client::server() const {
	return (_server && !view().address.isEmpty())
		? std::make_optional(Link{ view().address, *_server })
		: std::nullopt;
}

bool Client::canCreate(const Link &link) const {
	return link.invite || ranges::any_of(Clients(), [&](const auto &pair) {
		return pair.second->_member && (pair.second->_server == link.server);
	});
}

bool Client::canCreateAgain() const {
	const auto link = server();
	return link && canCreate(*link);
}

bool Client::canReplaceInvite(const Link &link) const {
	const auto stage = view().stage;
	return view().needsInvite
		&& link.invite
		&& (link.server == _server)
		&& (stage == Stage::Connected || stage == Stage::Creating);
}

void Client::replaceInvite(const Link &link) {
	withSession([=](std::optional<Session> session) {
		if (!session || !canReplaceInvite(link)) {
			return;
		}
		send(CommandCreate{ {
			link.invite,
			std::nullopt,
			*session,
		} }, 0, [=] { setNeedsInvite(false); });
	});
}

void Client::setNeedsInvite(bool needs) {
	if (view().needsInvite == needs) {
		return;
	}
	change([&](View &view) { view.needsInvite = needs; });
	_host->setValue(kInviteKey, needs
		? std::make_optional(QByteArray("1"))
		: std::nullopt);
}

void Client::withSession(Fn<void(std::optional<Session>)> done) {
	_api.request(MTPaccount_GetAuthorizations(
	)).done([=](const MTPaccount_Authorizations &result) {
		for (const auto &entry : result.data().vauthorizations().v) {
			const auto &data = entry.data();
			if (data.is_current()) {
				done(Session{
					.dateCreated = uint64(data.vdate_created().v),
					.apiId = uint64(uint32(data.vapi_id().v)),
					.platform = qs(data.vplatform()),
					.deviceModel = qs(data.vdevice_model()),
				});
				return;
			}
		}
		done(std::nullopt);
	}).fail([=] {
		done(std::nullopt);
	}).send();
}

void Client::connectTo(
		Stage stage,
		const Link &link,
		Fn<Command(Session)> command) {
	const auto creating = (stage == Stage::Creating);
	const auto again = _host
		&& (view().stage == stage)
		&& (_server == link.server);
	if (!again && view().stage != Stage::Off) {
		leaveNow();
	}
	change([&](View &view) {
		view.stage = stage;
		view.address = link.address;
		view.notices.clear();
		view.needsInvite = false;
		view.pairing = Pairing{ .waits = !creating };
	});
	_unseen.clear();
	const auto failed = [=](Result result) {
		if (view().stage != stage) {
			return;
		} else if (!creating) {
			change([&](View &view) {
				view.pairing = Pairing{
					.failure = ((result == TGSYNC_INVALID)
						? PairingFailure::Code
						: (result == TGSYNC_TOO_MANY_ATTEMPTS)
						? PairingFailure::Suspicious
						: PairingFailure::Timeout),
				};
			});
			return;
		}
		leaveNow();
		change([&](View &view) {
			view.notices.push_back({
				.text = TGHub::Text(SyncPhrase::RemoveFailed),
			});
		});
	};
	withSession([=](std::optional<Session> session) {
		if (view().stage != stage) {
			return;
		} else if (!session) {
			failed(TGSYNC_STATE);
			return;
		} else if (!_host) {
			startHost(HostConfig::Server{ link.server, link.address });
			_host->setValue(
				kStageKey,
				creating ? kStageCreate : kStageJoin);
			_host->listen(true);
		} else if (!creating) {
			_host->call(CommandStopPairing());
		}
		const auto weak = base::make_weak(this);
		const auto index = _hostIndex;
		_host->call(command(*session), [=](Result result) {
			if (result != TGSYNC_OK) {
				crl::on_main(weak, [=] {
					if (_hostIndex == index) {
						failed(result);
					}
				});
			}
		});
	});
}

void Client::create(const Link &link) {
	auto member = std::optional<Hash>();
	if (!link.invite) {
		for (const auto &[session, client] : Clients()) {
			if (client->_member && client->_server == link.server) {
				member = client->_member;
			}
		}
		if (!member) {
			return;
		}
	}
	connectTo(Stage::Creating, link, [=](Session session) {
		return CommandCreate{ { link.invite, member, session } };
	});
}

void Client::join(const Link &link, const QString &code) {
	connectTo(Stage::Joining, link, [=](Session session) {
		return CommandJoin{ { code, session } };
	});
}

void Client::connected() {
	const auto created = (view().stage == Stage::Creating);
	change([](View &view) {
		view.stage = Stage::Connected;
		view.pairing = Pairing{ .done = true };
	});
	_host->setValue(kStageKey, kStageConnected);
	_host->uploads(view().uploads);
	state()->syncBegan();
	state()->setSync(this);
	_host->setValue(kRepairedKey, kRepaired);
	_marksReady = true;
	passMarks();
	if (created) {
		passSettings();
	} else {
		_catchesUp = true;
		_host->setValue(kCatchesUpKey, QByteArray("1"));
	}
	startPassing(0);
}

// The rows stay until it is connected anew or given up.
void Client::disconnected(Stage stage, bool left) {
	if (const auto state = this->state()) {
		state->setSync(nullptr);
		if (left) {
			if (_holdsCleanupTill > base::unixtime::now()) {
				state->pauseCleanup();
			}
			// Only if the person has agreed to that.
			[[maybe_unused]] const auto saved = state->syncForget(
				(view().stage == Stage::Leaving) && !_leaveRestores);
		} else {
			state->syncEnded();
		}
	}
	if (left) {
		stopHost(true);
	}
	change([&](View &view) {
		view.stage = stage;
		view.pairing = Pairing();
		if (left) {
			view.status = HostStatus();
			view.devices.clear();
			view.used = std::nullopt;
		}
	});
	if (_host) {
		ghostWaits([](GhostTurnedOff &off) { off = GhostTurnedOff(); });
	}
	updateHidden();
}

void Client::leave(bool restore) {
	if (view().stage == Stage::Connected
		|| view().stage == Stage::Dishonest) {
		change([](View &view) { view.stage = Stage::Leaving; });
		_leaveRestores = restore;
		_host->setValue(kStageKey, restore ? kStageRestore : kStageLeave);
		passSeen();
		send(CommandLeave());
	} else {
		leaveNow();
	}
}

void Client::leaveNow() {
	const auto stage = view().stage;
	if (stage == Stage::Off) {
		return;
	}
	const auto state = this->state();
	const auto was = (stage != Stage::Creating) && (stage != Stage::Joining);
	if (state) {
		state->setSync(nullptr);
		if (was) {
			if (_holdsCleanupTill > base::unixtime::now()) {
				state->pauseCleanup();
			}
			// Only if the person has agreed to that.
			[[maybe_unused]] const auto saved = state->syncForget(
				(stage == Stage::Leaving) && !_leaveRestores);
		}
	}
	stopHost(true);
	change([](View &view) {
		view = View{ .address = view.address };
	});
	updateHidden();
}

void Client::resume() {
	if (view().stage == Stage::Dishonest) {
		change([](View &view) {
			view.stage = Stage::Connected;
			view.forked = std::nullopt;
		});
		send(CommandResume());
		startPassing(_passed);
	}
}

void Client::invite(bool insist) {
	if (view().stage != Stage::Connected) {
		return;
	}
	change([](View &view) { view.pairing = Pairing(); });
	const auto weak = base::make_weak(this);
	const auto index = _hostIndex;
	_host->call(CommandStopPairing());
	_host->call(CommandInvite{ insist }, [=](Result result) {
		if (result == TGSYNC_OK) {
			return;
		}
		crl::on_main(weak, [=] {
			if (_hostIndex == index) {
				const auto many = (result == TGSYNC_TOO_MANY_ATTEMPTS);
				change([&](View &view) {
					view.pairing.failure = many
						? PairingFailure::Suspicious
						: PairingFailure::Timeout;
					view.pairing.tooYoung = (result == TGSYNC_TOO_YOUNG);
					view.pairing.suspicious = many;
				});
			}
		});
	});
}

void Client::approve(bool allowed) {
	change([&](View &view) {
		view.pairing = Pairing{ .waits = allowed };
	});
	send(CommandApprove{ allowed });
}

void Client::stopPairing() {
	const auto stage = view().stage;
	change([](View &view) { view.pairing = Pairing(); });
	if (stage == Stage::Joining) {
		leaveNow();
	} else if (stage == Stage::Connected) {
		send(CommandStopPairing());
	}
}

void Client::remove(
		const Id &device,
		std::optional<TimeId> since,
		Fn<void(Result)> done) {
	if (!_host) {
		return;
	}
	forgetNotices(device);
	const auto weak = base::make_weak(this);
	const auto index = _hostIndex;
	_host->call(CommandRevoke{ {
		.device = device,
		.since = (since
			? std::make_optional(uint64(*since) * 1000)
			: std::nullopt),
	} }, [=](Result result) {
		crl::on_main(weak, [=] {
			if (_hostIndex != index) {
				return;
			} else if (result == TGSYNC_OK
				&& view().stage == Stage::Dishonest) {
				change([](View &view) {
					view.stage = Stage::Connected;
					view.forked = std::nullopt;
				});
				startPassing(_passed);
			}
			done(result);
		});
	});
}

void Client::setUploads(bool enabled) {
	if (view().uploads == enabled || !_host) {
		return;
	}
	change([&](View &view) { view.uploads = enabled; });
	setFlag(kUploadsKey, enabled);
	_host->uploads(enabled);
	if (enabled) {
		startPassing(0); // With the files of what was passed without them.
	}
}

void Client::setDownloads(bool enabled) {
	if (view().downloads != enabled) {
		change([&](View &view) { view.downloads = enabled; });
		setFlag(kDownloadsKey, enabled);
	}
}

std::vector<MessageHistory::State::Gone> Client::listHidden() const {
	const auto state = this->state();
	return state
		? state->syncListGone()
		: std::vector<MessageHistory::State::Gone>();
}

void Client::updateHidden() {
	_hiddenChanged = false;
	const auto hidden = listHidden();
	const auto state = this->state();
	const auto paused = state && state->cleanupPaused();
	auto by = QStringList();
	for (const auto &entry : hidden) {
		for (const auto &name : entry.by) {
			if (!by.contains(name)) {
				by.push_back(name);
			}
		}
	}
	change([&](View &view) {
		view.cleanupPaused = paused;
		view.hidden = int(hidden.size());
		view.hiddenBy = by;
	});
}

int Client::countErased() const {
	const auto state = this->state();
	return state ? state->syncCountErased() : 0;
}

void Client::confirmTerms() {
	if (const auto state = this->state()) {
		state->confirmTerms();
	}
	if (_host && _holdsCleanupTill) {
		_holdsCleanupTill = 0;
		_host->setValue(kHoldKey, std::nullopt);
	}
	updateHidden();
}

void Client::updateTerms() {
	const auto days = [&](ServerKey key) {
		const auto i = ranges::find(
			_told,
			SettingKey(KeyServer{ key }),
			&Setting::key);
		const auto number = (i != end(_told))
			? std::get_if<ValueNumber>(&i->value)
			: nullptr;
		return number ? int(std::min(number->value, kMaxRetention)) : 0;
	};
	change([&](View &view) {
		view.serverCopies = days(ServerKey::KeepCopies);
		view.serverMedia = days(ServerKey::KeepMedia);
	});
}

void Client::keepOnServer() {
	if (view().stage == Stage::Connected) {
		set(KeyServer{ ServerKey::KeepCopies }, 0);
		set(KeyServer{ ServerKey::KeepMedia }, 0);
		updateTerms();
	}
}

void Client::dropHidden() {
	if (const auto state = this->state()) {
		state->syncDropGone();
	}
	updateHidden();
}

void Client::takeBack() {
	if (const auto state = this->state()) {
		state->syncTakeBack();
	}
	updateHidden();
}

void Client::requestUsage() {
	updateHidden();
	if (view().stage == Stage::Connected) {
		send(CommandUsage());
	}
}

// ------------------------------------------------------------- the archive

void Client::record(Body &&body, Fn<void()> taken) {
	send(CommandRecord{ { Scope::Main, std::move(body) } }, 0, taken);
}

bool Client::upload(const Target &target, bool again) {
	if (!view().uploads) {
		return false;
	}
	const auto i = ranges::find(_uploads, target, &ToUpload::target);
	if (i != end(_uploads)) {
		i->again |= again;
	} else {
		_uploads.push_back({ target, again });
		startHashing();
	}
	return true;
}

void Client::download(const File &file) {
	send(CommandDownload{ { Scope::Main, file } });
}

bool Client::downloadsItself() const {
	return view().downloads;
}

bool Client::holdsCleanup() const {
	return !_opened // Not known yet.
		|| (view().stage != Stage::Connected)
		|| (_holdsCleanupTill > base::unixtime::now());
}

// The chats that couldn't be read were left out.
void Client::archiveRead() {
	if (_opened && view().stage == Stage::Connected) {
		startPassing(_passed);
	}
}

void Client::startPassing(TimeId since) {
	_passing = true;
	++_passIndex;
	if (_passed != since) {
		_passed = since;
		_host->setValue(kPassedKey, QByteArray::number(since));
	}
	_passStarted = base::unixtime::now();
	_passOwn.clear();
	const auto chats = state()->syncChats(since);
	_passChats = std::deque<PeerId>(begin(chats), end(chats));
	passMore();
}

void Client::passMore() {
	const auto state = this->state();
	if (!_passing || _passWaits || !_host || !state) {
		return;
	} else if (view().stage != Stage::Connected) {
		_passing = false; // From the same time once more, when it goes on.
		return;
	} else if (view().status.queued >= kPassLimit) {
		_passTimer.callOnce(kPassPause);
		return;
	}
	if (_passOwn.empty() && !_passChats.empty()) {
		_passPeer = _passChats.front();
		_passChats.pop_front();
		const auto own = state->syncOwn(_passPeer, _passed);
		_passOwn = std::deque<MessageHistory::State::Own>(
			begin(own),
			end(own));
	}
	for (auto i = 0; i != kPassPortion && !_passOwn.empty(); ++i) {
		const auto own = _passOwn.front();
		_passOwn.pop_front();
		state->syncPass(_passPeer, own);
	}
	const auto last = _passOwn.empty() && _passChats.empty();

	// Comes after all of them.
	const auto weak = base::make_weak(this);
	const auto index = _hostIndex;
	const auto started = _passStarted;
	const auto pass = _passIndex;
	_passWaits = true;
	_host->call(CommandTick(), [=](Result result) {
		crl::on_main(weak, [=] {
			if (_hostIndex != index) {
				return;
			}
			_passWaits = false;
			if (pass != _passIndex) {
				passMore();
			} else if (result != TGSYNC_OK) {
				// From the same time once more, when the disk is better.
				_passChats.clear();
				_passOwn.clear();
				const auto chats = this->state()->syncChats(_passed);
				_passChats.insert(end(_passChats), begin(chats), end(chats));
				_passTimer.callOnce(kPassRetry);
			} else if (last && (_hashing || !_uploads.empty())) {
				// What waits here would be forgotten with a restart.
				_passTimer.callOnce(kPassPause);
			} else if (last && this->state()->hasUnread()) {
				_passing = false; // See archiveRead().
			} else if (last) {
				_passing = false;
				_passed = started;
				_host->setValue(kPassedKey, QByteArray::number(started));
			} else {
				passMore();
			}
		});
	});
}

void Client::waitSeen(const HideRead::SeenTill &seen) {
	if (const auto peer = PeerFrom(seen.peer)) {
		_seen[{ seen.peer, seen.rootId }] = Seen{
			.peer = *peer,
			.root = (seen.rootId
				? std::make_optional(uint32(seen.rootId.bare))
				: std::nullopt),
			.last = { uint32(seen.date), uint32(seen.till.bare) },
		};
	}
}

void Client::passSeen() {
	_seenTimer.cancel();
	if (view().stage != Stage::Connected) {
		return;
	}
	for (const auto &[key, seen] : base::take(_seen)) {
		const auto &[peer, root] = key;
		const auto till = ::MsgId(seen.last.id);
		if (seenKnown(peer, root) < till) {
			_seenKnown[key] = till;
		}

		// Written down when the engine has it on the disk, not before.
		record(BodySeen{ seen }, [=, peer = peer, root = root] {
			saveSeenKnown(peer, root);
		});
	}
}

// Those made while it wasn't connected, or by an earlier build.
void Client::passMarks() {
	if (!_opened || !_marksReady || view().stage != Stage::Connected) {
		return;
	}
	for (const auto &seen : HideRead::SeenAll(_session)) {
		const auto i = _seen.find({ seen.peer, seen.rootId });
		if (seen.till > seenKnown(seen.peer, seen.rootId)
			&& (i == end(_seen) || seen.till > ::MsgId(i->second.last.id))
			&& Travels(seen.peer, _session->userId())) {
			waitSeen(seen);
		}
	}
	passSeen();
}

::MsgId Client::seenKnown(PeerId peer, ::MsgId root) const {
	const auto i = _seenKnown.find({ peer, root });
	return (i != end(_seenKnown)) ? i->second : ::MsgId();
}

void Client::setSeenKnown(PeerId peer, ::MsgId root, ::MsgId till) {
	if (seenKnown(peer, root) == till) {
		return;
	} else if (till) {
		_seenKnown[{ peer, root }] = till;
	} else {
		_seenKnown.remove({ peer, root });
	}
	saveSeenKnown(peer, root);
}

void Client::saveSeenKnown(PeerId peer, ::MsgId root) {
	const auto till = seenKnown(peer, root);
	_host->setValue(
		(kSeenPrefix
			+ QByteArray::number(SerializePeerId(peer))
			+ ':'
			+ QByteArray::number(qlonglong(root.bare))),
		(till
			? std::make_optional(QByteArray::number(qlonglong(till.bare)))
			: std::nullopt));
}

void Client::startHashing() {
	const auto state = this->state();
	while (!_hashing && !_uploads.empty() && _host && state) {
		if (!view().uploads || view().stage != Stage::Connected) {
			_uploads.clear();
			return;
		}
		const auto what = _uploads.front();
		_uploads.pop_front();
		if (const auto size = state->syncFileSize(what.target, what.again)) {
			_hashing = std::make_shared<Hashing>();
			_hashing->what = what;
			_hashing->size = size;
			hashMore(_hashing);
			return;
		}
	}
}

void Client::hashMore(std::shared_ptr<Hashing> hashing) {
	const auto state = this->state();
	if (_hashing != hashing || !state) {
		return;
	} else if (hashing->offset >= hashing->size) {
		hashingDone(hashing, true);
		return;
	}
	const auto weak = base::make_weak(this);
	const auto length = std::min(
		MessageHistory::kFileChunk,
		hashing->size - hashing->offset);
	state->syncFileRead(hashing->what.target, hashing->offset, int(length), [=](
			std::optional<QByteArray> bytes) {
		if (!bytes) {
			crl::on_main(weak, [=] { hashingDone(hashing, false); });
			return;
		}
		crl::async([=] {
			hashing->hash.addData(*bytes);
			crl::on_main(weak, [=] {
				hashing->offset += length;
				hashMore(hashing);
			});
		});
	});
}

void Client::hashingDone(std::shared_ptr<Hashing> hashing, bool good) {
	if (_hashing != hashing) {
		return;
	}
	_hashing = nullptr;
	const auto content = HashFrom(hashing->hash.result());
	if (good && content) {
		send(CommandUpload{ {
			.scope = Scope::Main,
			.target = hashing->what.target,
			.size = uint64(hashing->size),
			.content = *content,
			.again = hashing->what.again,
		} }, 0, [=, target = hashing->what.target] {
			if (const auto state = this->state()) {
				state->syncFilePassed(target);
			}
		});
	}
	startHashing();
}

// ------------------------------------------------------------------ events

void Client::apply(std::vector<Event> &&events, Fn<void(bool)> done) {
	auto applying = std::make_shared<Applying>();
	applying->events = std::move(events);
	applying->done = std::move(done);
	applyNext(std::move(applying));
}

void Client::applyNext(std::shared_ptr<Applying> applying) {
	const auto index = _hostIndex;
	const auto ghost = _ghost;
	while (applying->index < int(applying->events.size())) {
		const auto &event = applying->events[applying->index++];
		if (const auto file = std::get_if<EventDownloaded>(&event)) {
			applyDownloaded(file->value, [=](bool applied) {
				if (_hostIndex != index) {
					return;
				} else if (applied) {
					applyNext(applying);
				} else {
					applying->done(false);
				}
			});
			return;
		}
		apply(event);
		if (_hostIndex != index) {
			return; // The host is gone with everything that waited.
		}
	}
	if (ghost != _ghost) {
		if (const auto window = Core::App().windowFor(
				Window::SeparateId(&_session->account()))) {
			window->showToast(TGHub::Text(SyncPhrase::GhostChanged));
		}
	}
	const auto state = this->state();
	const auto applied = state && state->syncApplied();
	if (applied && base::take(_repaired)) {
		_repairs = false;
		_host->setValue(kRepairedKey, kRepaired);
		_marksReady = true;
		passMarks();
	}
	if (_hiddenChanged) {
		updateHidden(); // Another device may have brought some back.
	}
	applying->done(applied);
}

void Client::apply(const Event &event) {
	const auto state = this->state();
	v::match(event, [&](const EventMerged &data) {
		applyMerged(data.value.body);
		_hiddenChanged |= (view().hidden > 0);
	}, [&](const EventErased &data) {
		state->syncErased(data.value.body);
		_hiddenChanged |= (view().hidden > 0);
	}, [&](const EventReturned &data) {
		state->syncReturned(data.value.body);
		_hiddenChanged = true;
	}, [&](const EventHidden &data) {
		state->syncHidden(data.value);
	}, [&](const EventGone &data) {
		applyGone(data.value);
	}, [&](const EventSetting &data) {
		applySetting(data.value);
	}, [&](const EventShown &data) {
		if (data.value) {
			send(CommandShow{ data.value });
		} else {
			_showing = false;
			if (base::take(_showAgain)) {
				_showTimer.callOnce(kShowDelay);
			} else {
				_repaired = _repairs;
			}
		}
	}, [&](const EventDevices &data) {
		applyDevices(data.value.devices);
	}, [&](const EventRemoved &data) {
		const auto &[device, by, ended] = data.value;
		const auto &devices = view().devices;
		const auto self = ranges::find(devices, true, &Device::current);
		const auto own = (self != end(devices)) ? self->id : Id();
		if (device != own && !ranges::contains(by, own)) {
			notify({
				.text = Replaced(
					(ended
						? SyncPhrase::WarnRemovedEnded
						: SyncPhrase::WarnRemoved),
					deviceName(device),
					deviceNames(by).join(u", "_q)),
				.important = true,
				.key = "removed" + Encode(data.value),
			});
		}
	}, [&](const EventDistrusted &data) {
		const auto &[device, by] = data.value;
		notify({
			.text = Replaced(
				SyncPhrase::WarnDistrusted,
				deviceName(device),
				deviceNames(by).join(u", "_q)),
			.important = true,
			.key = "distrusted" + Encode(data.value),
		});
	}, [&](const EventRecovery &data) {
		applyRecovery(data.value);
	}, [&](const EventMember &data) {
		_member = data.value;
		_host->setValue(kMemberKey, BytesOf(data.value), true);
	}, [&](const EventSynced &) {
		if (base::take(_catchesUp)) {
			_host->setValue(kCatchesUpKey, std::nullopt);
		}
		setNeedsInvite(false);
	}, [&](const EventCode &data) {
		change([&](View &view) {
			view.pairing = Pairing{ .code = data.value };
		});
	}, [&](const EventAsks &data) {
		change([&](View &view) {
			view.pairing = Pairing{ .asks = data.value };
		});
	}, [&](const EventPaired &) {
		if (view().stage == Stage::Joining) {
			connected();
		} else {
			change([](View &view) {
				view.pairing = Pairing{ .done = true };
			});
		}
	}, [&](const EventPairingFailed &data) {
		change([&](View &view) {
			view.pairing = Pairing{ .failure = data.value };
		});
	}, [&](const EventUploaded &data) {
		state->syncMerged(BodyFile{ data.value });
	}, [&](const EventFileFailed &data) {
		state->syncFileFailed(
			data.value.target,
			data.value.reason == FileFailure::Gone);
	}, [&](const EventMissing &data) {
		const auto file = std::get_if<BodyFile>(&data.value.body);
		if (file && view().uploads) {
			_uploads.push_back({ file->value.target, true });
			startHashing();
		}
	}, [&](const EventUsage &data) {
		change([&](View &view) {
			view.used = data.value.blobs + data.value.text;
		});
	}, [&](const EventWarning &data) {
		applyWarning(data.value);
	}, [&](const EventStopped &data) {
		applyStop(data.value);
	}, [](const auto &) {
	});
}

void Client::applyDownloaded(const File &file, Fn<void(bool)> done) {
	struct Reading {
		Reading(
			const QString &folder,
			const Storage::EncryptionKey &copy,
			const Id &blob)
		: key(copy)
		, part(folder, key, blob) {
		}

		const Storage::EncryptionKey key;
		PartFile part;
	};
	const auto reading = std::make_shared<Reading>(
		_folder,
		_session->local().cacheKey(),
		file.blob);
	state()->syncDownloaded(file, [=](int64 offset, int length) {
		return reading->part.read(uint64(offset), length).value_or(
			QByteArray());
	}, std::move(done));
}

void Client::applyMerged(const Body &body) {
	const auto seen = std::get_if<BodySeen>(&body);
	if (!seen) {
		state()->syncMerged(body);
		return;
	}
	const auto peer = PeerTo(seen->value.peer);
	const auto root = ::MsgId(seen->value.root.value_or(0));
	const auto till = ::MsgId(seen->value.last.id);
	if (!peer
		|| !Travels(peer, _session->userId())
		|| !IsServerMsgId(till)) {
		return;
	}
	// A later one made here that the others haven't got yet stays.
	const auto i = _seen.find({ peer, root });
	const auto own = HideRead::SeenHere(_session, peer, root);
	const auto stays = (i != end(_seen) && ::MsgId(i->second.last.id) > till)
		|| (own > till && own > seenKnown(peer, root));
	setSeenKnown(peer, root, till);
	if (!stays) {
		HideRead::SeenElsewhere(_session, peer, root, till);
	}
}

void Client::applyGone(const Gone &gone) {
	const auto &what = gone.what;
	if (const auto seen = std::get_if<LostSeen>(&what)) {
		const auto peer = PeerTo(seen->value.peer);
		const auto root = ::MsgId(seen->value.root.value_or(0));
		setSeenKnown(peer, root, ::MsgId());
		HideRead::SeenElsewhere(_session, peer, root, ::MsgId());
	} else if (const auto setting = std::get_if<LostSetting>(&what)) {
		_told.erase(
			ranges::remove(_told, setting->value, &Setting::key),
			end(_told));
		_host->setValue(kToldKey, Encode(_told));
		updateTerms();

		// Those of Ghost Mode stay: the default would be less private.
		if (const auto ghost = std::get_if<KeyGhost>(&setting->value)) {
			ghostWaits([&](GhostTurnedOff &off) {
				off.unset(OptionOf(ghost->value));
			});
		}
		if (const auto saving = std::get_if<KeySaving>(&setting->value)) {
			applySaving(
				saving->value,
				SavingValue(Saving::Settings(), saving->value));
		} else if (const auto chat = std::get_if<KeyException>(
				&setting->value)) {
			if (chat->value.item == ExceptionItem::Save) {
				applyException(chat->value, uint32(Choice::Default));
			}
		}
	} else {
		state()->syncGone(what, deviceNames(gone.by));
		_hiddenChanged = true;
	}
}

void Client::applyDevices(const std::vector<Device> &devices) {
	const auto was = view().devices;
	change([&](View &view) { view.devices = devices; });
	_host->setValue(kDevicesKey, Encode(devices));
	if (view().stage == Stage::Creating
		&& ranges::any_of(devices, [](const Device &device) {
			return device.current && device.connected;
		})) {
		connected();
	}
}

void Client::applyStop(const Stop &stop) {
	if (v::is<StopLeft>(stop)) {
		disconnected(Stage::Off, true);
		return;
	}
	const auto removed = v::is<StopRemoved>(stop);
	const auto lost = v::is<StopLogLost>(stop);
	const auto forked = std::get_if<StopLogFork>(&stop);
	if (removed || lost) {
		disconnected(removed ? Stage::Removed : Stage::LogLost, false);
	} else {
		change([&](View &view) {
			view.stage = Stage::Dishonest;
			view.pairing = Pairing();
			view.forked = (forked && forked->value != Id())
				? std::make_optional(forked->value)
				: std::nullopt;
		});
	}
	const auto text = view().forked
		? Replaced(SyncPhrase::LogFork, deviceName(*view().forked))
		: TGHub::Text(removed
			? SyncPhrase::RemovedHere
			: lost
			? SyncPhrase::LogLost
			: SyncPhrase::Dishonest);
	// The screen shows it by the stage.
	showOnce({
		.text = text,
		.important = true,
		.key = "stop" + Encode(stop),
	});
}

void Client::applyRecovery(const Recovery &recovery) {
	const auto &[changed, by] = recovery;
	const auto set = (changed == RecoveryChange::Set)
		|| (changed == RecoveryChange::Replaced);
	notify({
		.text = Replaced(
			(set
				? SyncPhrase::WarnRecoverySet
				: (changed == RecoveryChange::Void)
				? SyncPhrase::WarnRecoveryVoid
				: SyncPhrase::WarnRecoveryDropped),
			deviceNames(by).join(u", "_q)),
		.important = set,
		.key = "recovery" + Encode(recovery),
	});
}

void Client::applyWarning(const Warning &warning) {
	const auto repeated = v::is<WarningUnreadable>(warning)
		|| v::is<WarningNotUnderstood>(warning);
	const auto tell = [&](const QString &text, bool important = false) {
		notify({
			.text = text,
			.important = important,
			.key = Encode(warning),
		}, repeated);
	};
	const auto about = [&](
			SyncPhrase phrase,
			const Id &device,
			bool important = false) {
		tell(Replaced(phrase, deviceName(device)), important);
	};
	v::match(warning, [&](const WarningServer &) {
		tell(TGHub::Text(SyncPhrase::WarnServer));
	}, [&](const WarningRestored &) {
		tell(TGHub::Text(SyncPhrase::WarnRestored), true);
	}, [&](const WarningMoved &data) {
		if (MayMove(view().address, data.value)) {
			change([&](View &view) { view.address = data.value; });
			updateRefused();
		}
	}, [&](const WarningNoRoom &) {
		tell(TGHub::Text(SyncPhrase::WarnNoRoom));
	}, [&](const WarningDenied &) {
		tell(TGHub::Text(SyncPhrase::WarnDenied));
	}, [&](const WarningInviteGone &) {
		setNeedsInvite(true);
		tell(TGHub::Text(SyncPhrase::WarnInviteGone));
	}, [&](const WarningWithheld &data) {
		about(SyncPhrase::WarnWithheld, data.value, true);
	}, [&](const WarningSilent &data) {
		about(SyncPhrase::WarnSilent, data.value);
	}, [&](const WarningNotUnderstood &data) {
		about(SyncPhrase::WarnNotUnderstood, data.value);
	}, [&](const WarningNotRemoved &data) {
		about(SyncPhrase::WarnNotRemoved, data.value);
	}, [&](const WarningNoSnapshot &) {
		tell(TGHub::Text(SyncPhrase::WarnNoSnapshot));
	}, [&](const WarningClock &) {
		tell(TGHub::Text(SyncPhrase::WarnClock));
	}, [&](const WarningUnreadable &data) {
		about(SyncPhrase::WarnUnreadable, data.value);
	}, [&](const WarningStillCounts &data) {
		about(SyncPhrase::WarnStillCounts, data.value, true);
	}, [&](const WarningContradicts &data) {
		tell(Replaced(
			SyncPhrase::WarnContradicts,
			deviceName(data.value.log),
			deviceName(data.value.by)));
	}, [&](const WarningLeftOut &data) {
		tell(TGHub::Text(SyncPhrase::WarnLeftOut).replace(
			u"{devices}"_q,
			deviceNames(data.value).join(u", "_q)), true);
	}, [&](const WarningUnsent &data) {
		tell(TGHub::Text(SyncPhrase::WarnUnsent).replace(
			u"{count}"_q,
			QString::number(data.value)), true);
	}, [&](const WarningAlsoRemoved &data) {
		tell(TGHub::Text(SyncPhrase::WarnAlsoRemoved).replace(
			u"{devices}"_q,
			deviceNames(data.value).join(u", "_q)), true);
	}, [&](const WarningNothingSince &data) {
		about(SyncPhrase::WarnNothingSince, data.value, true);
	}, [&](const WarningNotConnected &) {
		_host->setValue(kStageKey, kStageBroken);
		disconnected(Stage::Damaged, false);
	});
}

QString Client::deviceName(const Id &id) const {
	const auto &devices = view().devices;
	const auto i = ranges::find(devices, id, &Device::id);
	return (i == end(devices))
		? TGHub::Text(SyncPhrase::UnknownDevice)
		: i->session.deviceModel.isEmpty()
		? i->session.platform
		: i->session.deviceModel;
}

QStringList Client::deviceNames(const std::vector<Id> &ids) const {
	auto names = QStringList();
	for (const auto &id : ids) {
		names.push_back(deviceName(id).simplified());
	}
	if (names.isEmpty()) {
		names.push_back(deviceName(Id()));
	}
	return names;
}

// "Repeated" are those told again at every start. All others come once, so
// it has happened once more.
void Client::notify(Notice &&notice, bool repeated) {
	if (!repeated) {
		_noticed.remove(notice.key);
	}
	if (!ranges::contains(view().notices, notice.key, &Notice::key)) {
		change([&](View &view) { view.notices.push_back(notice); });
		_unseen.push_back(notice);
		saveNotices();
	}
	if (notice.important) {
		showOnce(notice);
	}
}

void Client::saveNotices() {
	if (_host) {
		_host->setValue(kNoticesKey, _unseen.empty()
			? std::nullopt
			: std::make_optional(Encode(_unseen)));
	}
}

void Client::noticesSeen() {
	if (_opened && !_unseen.empty()) {
		_unseen.clear();
		saveNotices();
	}
}

// Of an earlier attempt: this one may end in the same way.
void Client::forgetNotices(const Id &device) {
	const auto keys = std::array{
		Encode(Warning(WarningNotRemoved{ device })),
		Encode(Warning(WarningStillCounts{ device })),
		Encode(Warning(WarningNothingSince{ device })),
	};
	const auto about = [&](const Notice &notice) {
		return ranges::contains(keys, notice.key);
	};
	for (const auto &key : keys) {
		_noticed.remove(key);
	}
	_unseen.erase(ranges::remove_if(_unseen, about), end(_unseen));
	saveNotices();
	change([&](View &view) {
		view.notices.erase(
			ranges::remove_if(view.notices, about),
			end(view.notices));
	});
}

void Client::showOnce(const Notice &notice) {
	if (!_noticed.contains(notice.key)
		&& !ranges::contains(_important, notice.key, &Notice::key)) {
		_important.push_back(notice);
		showImportant();
	}
}

void Client::showImportant() {
	if (_important.empty() || Core::App().passcodeLocked()) {
		return;
	}
	const auto window = Core::App().windowFor(
		Window::SeparateId(&_session->account()));
	if (!window || !window->maybeSession()) {
		return;
	}
	const auto shown = base::take(_important);
	for (const auto &notice : shown) {
		_noticed.emplace(notice.key);
	}
	if (_host) {
		_host->setValue(kNoticedKey, Encode(
			std::vector<QByteArray>(begin(_noticed), end(_noticed))));
	}
	for (const auto &notice : shown) {
		window->uiShow()->show(Ui::MakeInformBox({
			.text = rpl::single(notice.text),
			.title = Value(SyncPhrase::Title),
		}));
	}
}

// ---------------------------------------------------------------- settings

void Client::set(SettingKey key, uint32 value) {
	const auto setting = Setting{ key, ValueNumber{ value } };
	const auto i = ranges::find(_told, key, &Setting::key);
	if (i != end(_told)) {
		*i = setting;
	} else {
		_told.push_back(setting);
	}
	_host->setValue(kToldKey, Encode(_told));
	send(CommandSet{ setting });
}

// Until the rows are read, a change waits as the difference to what was.
bool Client::passesSettings() const {
	return _opened || (view().stage != Stage::Connected);
}

void Client::savingChanged(const Saving::Settings &now) {
	if (!passesSettings()) {
		return;
	}
	const auto was = std::exchange(_saving, now);
	if (view().stage != Stage::Connected || was == now) {
		return;
	}
	for (const auto key : SharedSavingKeys()) {
		const auto value = SavingValue(now, key);
		if (value != SavingValue(was, key)) {
			set(KeySaving{ key }, value);
			if (RetentionOf(key) && _holdsCleanupTill) {
				_holdsCleanupTill = 0;
				_host->setValue(kHoldKey, std::nullopt);
			}
		}
	}
	if (SavesMore(now, was)) {
		_showTimer.callOnce(kShowDelay);
	}
}

void Client::ghostChanged(const Ghost::Settings &now) {
	if (!passesSettings()) {
		return;
	}
	const auto was = std::exchange(_ghost, now);
	if (was == now || !passesGhost()) {
		return;
	}
	ghostWaits([&](GhostTurnedOff &off) { off.changedHere(was, now); });
	passGhost(PassedFrom(was, now, false, false));
	for (const auto key : kGhostKeys) {
		const auto value = GhostValue(now, key);
		if (!OfSwitch(key) && MorePrivate(key, value, GhostValue(was, key))) {
			set(KeyGhost{ key }, value);
		}
	}
}

// Also while Sync has stopped: the engine keeps it until it goes on.
bool Client::passesGhost() const {
	return _host
		&& _opened
		&& (view().stage == Stage::Connected
			|| view().stage == Stage::Dishonest);
}

bool Client::othersConnected() const {
	return passesGhost()
		&& ranges::any_of(view().devices, [](const Device &device) {
			return device.connected && !device.current;
		});
}

void Client::turnGhost(
		const Ghost::Settings &now,
		bool everywhere,
		bool bySwitch) {
	if (passesGhost()) {
		const auto was = std::exchange(_ghost, now); // Not passed twice.
		ghostWaits([&](GhostTurnedOff &off) { off.changedHere(was, now); });
		passGhost(PassedFrom(was, now, everywhere, bySwitch));
	}
	Ghost::Set(_session, now);
}

void Client::passGhost(const GhostPassed &passed) {
	for (const auto key : kGhostKeys) {
		if (const auto option = OptionOf(key); passed.on & option) {
			set(KeyGhost{ key }, 1);
		} else if (passed.off & option) {
			set(KeyGhost{ key }, 0);
		}
	}
}

// Kept on the disk: it is told only once.
void Client::ghostWaits(Fn<void(GhostTurnedOff&)> method) {
	const auto was = _ghostOff.waiting();
	method(_ghostOff);
	if (const auto now = _ghostOff.waiting(); now != was) {
		_host->setValue(kGhostOffKey, now
			? std::make_optional(QByteArray::number(now.value()))
			: std::nullopt);
	}
}

Window::Controller *Client::openWindow() const {
	if (!_appActive
		|| Core::App().passcodeLocked()
		|| _session->updates().isIdle()) {
		return nullptr;
	}
	const auto window = Core::App().windowFor(
		Window::SeparateId(&_session->account()));
	return (window
		&& window->maybeSession() == _session
		&& window->widget()->isVisible()
		&& !window->widget()->isMinimized())
		? window
		: nullptr;
}

void Client::showGhostOff() {
	if (!_ghostOff.waiting()
		|| !_host
		|| view().stage != Stage::Connected) {
		return;
	}
	const auto window = openWindow();
	auto taken = GhostTurnedOff::Taken();
	ghostWaits([&](GhostTurnedOff &off) {
		taken = off.take(_ghost, window != nullptr);
	});
	if (!taken.off) {
		return;
	}
	_ghost = taken.settings; // So that it isn't passed back.
	Ghost::SetQuietly(_session, taken.settings, kGhostOffShown);

	const auto weak = base::make_weak(this);
	const auto shown = std::make_shared<
		base::weak_ptr<Ui::Toast::Instance>>();
	*shown = window->uiShow()->showToast({
		.text = TextWithEntities{
			TGHub::Text(SyncPhrase::GhostTurnedOff)
		}.append(u"\n"_q).append(
			tr::link(TGHub::Text(SyncPhrase::GhostKeepHere))),
		.filter = [=, off = taken.off](
				const ClickHandlerPtr &,
				Qt::MouseButton button) {
			if (button != Qt::LeftButton) {
				return false;
			} else if (const auto strong = weak.get()) {
				strong->keepGhost(off);
			}
			if (const auto toast = shown->get()) {
				toast->hideAnimated();
			}
			return false;
		},
		.acceptinput = true,
		.duration = kGhostOffShown,
	});
}

// Only on this device, the others stay as they are.
void Client::keepGhost(Ghost::Options off) {
	auto now = Ghost::Get(_session);
	now.options |= off;
	_ghost = now;
	Ghost::Set(_session, now);
}

void Client::exceptionsChanged() {
	if (!passesSettings()) {
		return;
	}
	const auto was = std::exchange(
		_exceptions,
		Exceptions::All(_session));
	if (view().stage != Stage::Connected) {
		return;
	}
	const auto find = [](
			const std::vector<Exceptions::Exception> &list,
			const Exceptions::Exception &what) {
		const auto i = ranges::find_if(list, [&](const auto &entry) {
			return (entry.peer == what.peer) && (entry.kind == what.kind);
		});
		return (i != end(list)) ? i->choice : Choice::Default;
	};
	const auto pass = [&](
			const Exceptions::Exception &entry,
			Choice from,
			Choice to) {
		const auto peer = PeerFrom(entry.peer);
		const auto saving = (entry.kind == ExceptionKind::Saving);
		if (from == to
			|| !peer
			|| !Travels(entry.peer, _session->userId())
			|| (!saving && !MorePrivate(to, from))) {
			return;
		}
		set(KeyException{ {
			.peer = *peer,
			.item = ExceptionItem(entry.kind),
		} }, uint32(to));
		if (saving && to != Choice::Never) {
			_showTimer.callOnce(kShowDelay);
		}
	};
	for (const auto &entry : _exceptions) {
		pass(entry, find(was, entry), entry.choice);
	}
	for (const auto &entry : was) {
		if (find(_exceptions, entry) == Choice::Default) {
			pass(entry, entry.choice, Choice::Default);
		}
	}
}

void Client::passSettings() {
	for (const auto key : SharedSavingKeys()) {
		set(KeySaving{ key }, SavingValue(_saving, key));
	}
	const auto usual = Ghost::Settings();
	for (const auto key : kGhostKeys) {
		const auto value = GhostValue(_ghost, key);
		if (MorePrivate(key, value, GhostValue(usual, key))) {
			set(KeyGhost{ key }, value);
		}
	}
	_exceptions.clear();
	exceptionsChanged();
}

void Client::applySetting(const Setting &setting) {
	const auto number = std::get_if<ValueNumber>(&setting.value);
	if (!number) {
		return;
	}
	const auto ghost = std::get_if<KeyGhost>(&setting.key);
	const auto ofSwitch = ghost && OfSwitch(ghost->value);
	const auto i = ranges::find(_told, setting.key, &Setting::key);
	auto same = false;
	if (i == end(_told)) {
		_told.push_back(setting);
	} else if (*i != setting) {
		*i = setting;
	} else if (_showing && !ofSwitch) {
		return; // Since then it was perhaps made weaker here.
	} else {
		same = true;
	}
	_host->setValue(kToldKey, Encode(_told));
	v::match(setting.key, [&](const KeySaving &key) {
		applySaving(key.value, number->value);
	}, [&](const KeyGhost &key) {
		applyGhost(key.value, number->value, same);
	}, [&](const KeyException &key) {
		applyException(key.value, number->value);
	}, [&](const KeyServer &) {
		updateTerms();
	});
}

void Client::applySaving(SavingKey key, uint32 value) {
	const auto was = _saving;
	auto now = was;
	if (const auto kind = RetentionOf(key)) {
		if (value > kMaxRetention) {
			return;
		}
		now.setRetention(*kind, int(value));
		if (Shorter(int(value), was.retention(*kind))) {
			_holdsCleanupTill = base::unixtime::now() + kHoldCleanup;
			_host->setValue(kHoldKey, QByteArray::number(_holdsCleanupTill));
		}
	} else if (int(key) < kSharedFlags && value <= 1) {
		const auto flag = Saving::Flag(1U << int(key));
		if (value) {
			now.flags |= flag;
		} else {
			now.flags &= ~Saving::Flags(flag);
		}
	}
	if (now != was) {
		_saving = now; // So that it isn't passed back.
		Saving::Set(_session, now);
		if (SavesMore(now, was)) {
			_showTimer.callOnce(kShowDelay);
		}
	}
}

// "Same" is what was told before. The engine repeats it, also to the device
// that has set it: "on" counts each time, "off" doesn't turn off what the
// person has kept on here.
void Client::applyGhost(GhostKey key, uint32 value, bool same) {
	const auto limit = (key == GhostKey::Silent)
		? uint32(Ghost::SendWithoutSound::Always)
		: 1;
	if (!ranges::contains(kGhostKeys, key) || value > limit) {
		return;
	}
	auto now = _ghost;
	if (OfSwitch(key)) {
		ghostWaits([&](GhostTurnedOff &off) {
			now = off.came(
				now,
				OptionOf(key),
				(value != 0),
				same || _catchesUp || _showing);
		});
		if (_ghostOff.waiting()) {
			_ghostOffTimer.callOnce(kGhostOffDelay);
		}
		if (now != _ghost) {
			_ghost = now;
			Ghost::Set(_session, now);
		}
		return;
	} else if (!MorePrivate(key, value, GhostValue(_ghost, key))) {
		return;
	}
	SetGhostValue(now, key, value);
	_ghost = now;
	Ghost::Set(_session, now);
}

void Client::applyException(const ChatException &chat, uint32 value) {
	const auto peer = PeerTo(chat.peer);
	const auto kind = ExceptionKind(chat.item);
	if (!peer
		|| !Travels(peer, _session->userId())
		|| value > uint32(Choice::Always)) {
		return;
	}
	const auto was = Exceptions::Get(_session, peer, kind);
	const auto now = Choice(value);
	const auto saving = (kind == ExceptionKind::Saving);
	if (was == now || (!saving && !MorePrivate(now, was))) {
		return;
	}
	const auto i = ranges::find_if(_exceptions, [&](const auto &entry) {
		return (entry.peer == peer) && (entry.kind == kind);
	});
	// So that it isn't passed back.
	if (i == end(_exceptions)) {
		_exceptions.push_back({ peer, kind, now });
	} else {
		i->choice = now;
	}
	Exceptions::Set(_session, peer, kind, now);
	if (saving && now != Choice::Never) {
		_showTimer.callOnce(kShowDelay);
	}
}

// The engine repeats everything, what isn't wanted here is dropped again.
void Client::showAll() {
	if (view().stage != Stage::Connected) {
		return;
	} else if (_showing || !_opened) {
		_showAgain = true;
		return;
	}
	_showing = true;
	const auto weak = base::make_weak(this);
	const auto index = _hostIndex;
	_host->call(CommandShow{ std::nullopt }, [=](Result result) {
		if (result != TGSYNC_OK && result != TGSYNC_BROKEN) {
			crl::on_main(weak, [=] {
				if (_hostIndex == index) {
					_showing = false;
				}
			});
		}
	});
}

void Start(not_null<Main::Session*> session) {
	Clients().emplace(session, std::make_unique<Client>(session));
	session->lifetime().add([=] {
		Clients().remove(session);
	});
}

Client *Lookup(not_null<Main::Session*> session) {
	const auto &clients = Clients();
	const auto i = clients.find(session);
	return (i != end(clients)) ? i->second.get() : nullptr;
}

} // namespace TGHub::Sync
