/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_ghost.h"

#include "api/api_common.h"
#include "api/api_updates.h"
#include "apiwrap.h"
#include "base/timer.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "core/application.h"
#include "data/components/ephemeral_messages.h"
#include "data/data_forum_topic.h"
#include "data/data_groups.h"
#include "data/data_histories.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_replies_list.h"
#include "data/data_saved_sublist.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "tghub/tghub_exceptions.h"
#include "tghub/tghub_lang.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/widgets/popup_menu.h"
#include "window/notifications_manager.h"
#include "styles/style_menu_icons.h"

namespace TGHub::Ghost {
namespace {

// Ints in the account's encrypted prefs (Storage::Account::writePref),
// a missing one means its default:
// - the bits of Settings::options, all off by default;
// - the bits of Settings::locked;
// - the rest, the bits below, zero meaning the defaults.
constexpr auto kOptionsKey = std::string_view("tghub_ghost_mode");
constexpr auto kLockedKey = std::string_view("tghub_ghost_locked");
constexpr auto kExtraKey = std::string_view("tghub_ghost_extra");

constexpr auto kReadAfterActionOff = 0x01;
constexpr auto kUseScheduledMessages = 0x02;
constexpr auto kSuggestForStories = 0x04;
// 0x08 was a "Hide read locally" switch, now gone: ignored, not written.
constexpr auto kSendWithoutSoundShift = 8;
constexpr auto kSendWithoutSoundMask = 0x03;

// "Use scheduled messages": the delay of a message, of one with an upload.
constexpr auto kScheduleDelay = TimeId(12);
constexpr auto kUploadDelayMin = TimeId(6);
constexpr auto kUploadSecondsPerMegabyte = 0.7;

// "Go offline automatically": after a message the server confirmed, after
// a reaction (its request is just being sent).
constexpr auto kOfflineAfterSent = crl::time(500);
constexpr auto kOfflineAfterReaction = crl::time(2000);

int ManualReadDepth = 0;
int EphemeralSendDepth = 0;

// Comment threads open in some window: "Read on interaction" reads them.
std::vector<base::weak_ptr<Data::RepliesList>> OpenComments;

[[nodiscard]] rpl::event_stream<not_null<Main::Session*>> &Changes() {
	static auto result = rpl::event_stream<not_null<Main::Session*>>();
	return result;
}

[[nodiscard]] int ReadInt(
		not_null<Main::Session*> session,
		std::string_view key) {
	return session->local().readPref<int>(key, 0);
}

void WriteInt(
		not_null<Main::Session*> session,
		std::string_view key,
		int value) {
	if (value) {
		session->local().writePref<int>(key, value);
	} else {
		session->local().clearPref(key);
	}
}

[[nodiscard]] Options ReadOptions(
		not_null<Main::Session*> session,
		std::string_view key) {
	return Options::from_raw(uint32(ReadInt(session, key)));
}

[[nodiscard]] bool Has(not_null<Main::Session*> session, Option option) {
	return (ReadOptions(session, kOptionsKey) & option) != 0;
}

[[nodiscard]] bool SendsOffline(not_null<Main::Session*> session) {
	const auto options = ReadOptions(session, kOptionsKey);
	return (options & Option::SendOfflineAfterOnline)
		&& (options & Option::DontSendOnline);
}

using OfflineTimers = base::flat_map<
	not_null<Main::Session*>,
	std::unique_ptr<base::Timer>>;

[[nodiscard]] OfflineTimers &Timers() {
	static auto result = OfflineTimers();
	return result;
}

void SendOfflineAfter(not_null<Main::Session*> session, crl::time delay) {
	if (!SendsOffline(session)) {
		return;
	}
	auto &timers = Timers();
	auto i = timers.find(session);
	if (i == end(timers)) {
		i = timers.emplace(
			session,
			std::make_unique<base::Timer>([=] {
				if (SendsOffline(session)) {
					session->api().request(
						MTPaccount_UpdateStatus(MTP_bool(true))
					).send();
				}
			})).first;
		session->lifetime().add([=] {
			Timers().remove(session);
		});
	}
	// A later action moves the request: one per burst.
	i->second->callOnce(delay);
}

void CancelOffline(not_null<Main::Session*> session) {
	const auto i = Timers().find(session);
	if (i != end(Timers())) {
		i->second->cancel();
	}
}

[[nodiscard]] auto &QuietTill() {
	static auto result = base::flat_map<
		not_null<Main::Session*>,
		crl::time>();
	return result;
}

// Another device has turned Ghost Mode off, nobody has touched this one yet.
[[nodiscard]] bool Quiet(not_null<Main::Session*> session) {
	const auto i = QuietTill().find(session);
	if (i == end(QuietTill())) {
		return false;
	} else if (Core::App().lastNonIdleTime() <= i->second) {
		return true;
	}
	QuietTill().erase(i);
	return false;
}

void Write(not_null<Main::Session*> session, const Settings &settings) {
	const auto was = Get(session);
	if (was == settings) {
		return;
	}
	WriteInt(session, kOptionsKey, int(settings.options.value()));
	WriteInt(session, kLockedKey, int(settings.locked.value()));
	WriteInt(
		session,
		kExtraKey,
		(settings.readAfterAction ? 0 : kReadAfterActionOff)
			| (settings.useScheduledMessages ? kUseScheduledMessages : 0)
			| (settings.suggestForStories ? kSuggestForStories : 0)
			| (int(settings.sendWithoutSound) << kSendWithoutSoundShift));
	Changes().fire_copy(session);

	if (!SendsOffline(session)) {
		CancelOffline(session);
	}
	const auto online = Option::DontSendOnline;
	if ((was.options & online) != (settings.options & online)) {
		// Switched on while the app is in use: one "offline" goes out.
		// Switched off: "online" goes out as usual if the app is in use.
		session->api().updates().updateOnline();
	}
}

} // namespace

bool Settings::active() const {
	auto any = false;
	for (const auto option : kAllOptions) {
		if (options & option) {
			any = true;
		} else if (!(locked & option)) {
			return false;
		}
	}
	return any;
}

Settings Settings::withGhostMode(bool enabled) const {
	auto result = *this;
	for (const auto option : kAllOptions) {
		if (locked & option) {
			continue;
		} else if (enabled) {
			result.options |= option;
		} else {
			result.options &= ~Options(option);
		}
	}
	return result;
}

bool Settings::sendsSilent() const {
	switch (sendWithoutSound) {
	case SendWithoutSound::Never: return false;
	case SendWithoutSound::InGhostMode: return active();
	case SendWithoutSound::Always: return true;
	}
	Unexpected("SendWithoutSound in TGHub::Ghost::Settings::sendsSilent.");
}

Settings Get(not_null<Main::Session*> session) {
	const auto extra = ReadInt(session, kExtraKey);
	const auto silent = (extra >> kSendWithoutSoundShift)
		& kSendWithoutSoundMask;
	return {
		.options = ReadOptions(session, kOptionsKey),
		.locked = ReadOptions(session, kLockedKey),
		.readAfterAction = !(extra & kReadAfterActionOff),
		.useScheduledMessages = (extra & kUseScheduledMessages) != 0,
		.sendWithoutSound = (silent == int(SendWithoutSound::Always))
			? SendWithoutSound::Always
			: (silent == int(SendWithoutSound::InGhostMode))
			? SendWithoutSound::InGhostMode
			: SendWithoutSound::Never,
		.suggestForStories = (extra & kSuggestForStories) != 0,
	};
}

rpl::producer<Settings> Value(not_null<Main::Session*> session) {
	return rpl::single(
		Get(session)
	) | rpl::then(Changes().events(
	) | rpl::filter([=](not_null<Main::Session*> changed) {
		return (changed == session);
	}) | rpl::map([=] {
		return Get(session);
	}));
}

void Set(not_null<Main::Session*> session, const Settings &settings) {
	Write(session, settings);
}

void SetQuietly(
		not_null<Main::Session*> session,
		const Settings &settings,
		crl::time quiet) {
	if (!QuietTill().contains(session)) {
		session->lifetime().add([=] {
			QuietTill().remove(session);
		});
	}
	QuietTill()[session] = crl::now() + quiet;
	Write(session, settings);
}

rpl::producer<> Changed() {
	return Changes().events() | rpl::to_empty;
}

bool HoldsReads(not_null<Main::Session*> session, PeerId peer) {
	using Choice = Exceptions::Choice;
	switch (Exceptions::Get(session, peer, Exceptions::Kind::Reading)) {
	case Choice::Never: return true;
	case Choice::Always: return false;
	case Choice::Default: break;
	}
	return Has(session, Option::DontReadMessages);
}

bool HoldsReads(not_null<const History*> history) {
	return HoldsReads(&history->session(), history->peer->id);
}

bool HidesReadLocally(not_null<Main::Session*> session, PeerId peer) {
	return HoldsReads(session, peer);
}

bool HidesTyping(not_null<PeerData*> peer) {
	using Choice = Exceptions::Choice;
	switch (Exceptions::Get(peer, Exceptions::Kind::Typing)) {
	case Choice::Never: return true;
	case Choice::Always: return false;
	case Choice::Default: break;
	}
	return Has(&peer->session(), Option::DontSendTyping);
}

bool HidesOnline(not_null<Main::Session*> session) {
	return Has(session, Option::DontSendOnline) || Quiet(session);
}

bool HidesStoryView(not_null<Main::Session*> session) {
	return Has(session, Option::DontReadStories);
}

bool HidesListen(not_null<HistoryItem*> item) {
	if (!HoldsReads(item->history())
		|| !item->isIncomingUnreadMedia()) {
		return false;
	}
	const auto media = item->media();
	return !(media && media->ttlSeconds()) && !item->ttlDestroyAt();
}

bool HoldsAutoRead(not_null<HistoryItem*> item) {
	const auto history = item->history();
	const auto waits = Quiet(&history->session())
		&& (Exceptions::Get(history->peer, Exceptions::Kind::Reading)
			!= Exceptions::Choice::Always);
	if ((!HoldsReads(history) && !waits) || ManualRead::Active()) {
		return false;
	}
	if (!item->isRegular()) {
		// Local only messages never reach the server.
		history->owner().histories().readClientSideMessage(item);
	}
	auto &notifications = Core::App().notifications();
	if (const auto topic = item->topic()) {
		notifications.clearIncomingFromTopic(topic);
	}
	if (const auto sublist = item->savedSublist()) {
		notifications.clearIncomingFromSublist(sublist);
	}
	notifications.clearIncomingFromHistory(history);
	return true;
}

namespace {

// "Read on interaction" is off while "Use scheduled messages" is on: both
// may still be on from an older version.
[[nodiscard]] bool ReadsAfterAction(const Settings &settings) {
	return settings.readAfterAction && !settings.useScheduledMessages;
}

} // namespace

// "Never read" reads only with "Read": not on actions either.
[[nodiscard]] Exceptions::Choice ReadingException(
		not_null<const History*> history) {
	return Exceptions::Get(history->peer, Exceptions::Kind::Reading);
}

bool HoldsReadOnSend(not_null<History*> history) {
	if (ManualRead::Active()) {
		return false;
	}
	switch (ReadingException(history)) {
	case Exceptions::Choice::Never: return true;
	case Exceptions::Choice::Always: return false;
	case Exceptions::Choice::Default: break;
	}
	const auto settings = Get(&history->session());
	return (settings.options & Option::DontReadMessages)
		&& (!ReadsAfterAction(settings) || EphemeralSend::Active());
}

// "Read on interaction" is what reads the chat on an action now.
[[nodiscard]] bool ReadsOnActionOnly(not_null<History*> history) {
	if (ManualRead::Active()
		|| (ReadingException(history) != Exceptions::Choice::Default)) {
		return false;
	}
	const auto settings = Get(&history->session());
	return (settings.options & Option::DontReadMessages)
		&& ReadsAfterAction(settings);
}

void CommentsOpened(not_null<Data::RepliesList*> list) {
	OpenComments.erase(
		ranges::remove_if(OpenComments, [](const auto &weak) {
			return !weak.get();
		}),
		end(OpenComments));
	OpenComments.push_back(base::make_weak(list.get()));
}

bool ReadsCommentsOnly(
		not_null<History*> history,
		MsgId rootId,
		bool inThread) {
	if (!rootId || history->isForum() || !ReadsOnActionOnly(history)) {
		return false;
	}
	auto lists = std::vector<not_null<Data::RepliesList*>>();
	for (const auto &weak : OpenComments) {
		if (const auto list = weak.get()) {
			if (list->tghubHistory() == history
				&& list->tghubRootId() == rootId) {
				lists.push_back(list);
			}
		}
	}
	for (const auto list : lists) {
		list->tghubReadTillEnd();
	}
	if (!lists.empty()) {
		return true;
	} else if (!inThread) {
		return false;
	}
	// A reply in the group itself has General for its root: only the
	// comments of a known channel post are a thread here.
	const auto root = history->owner().message(history->peer->id, rootId);
	const auto post = root ? root->lookupDiscussionPostOriginal() : nullptr;
	if (!post) {
		return false;
	}
	// What RepliesList::sendReadTillRequest sends, for this thread only.
	const auto views = post->Get<HistoryMessageViews>();
	if (const auto till = views ? views->commentsMaxId : MsgId()) {
		history->session().api().request(MTPmessages_ReadDiscussion(
			history->peer->input(),
			MTP_int(rootId.bare),
			MTP_int(till.bare)
		)).send();
		post->setCommentsInboxReadTill(till);
	}
	return true;
}

bool HoldsReadOnSend(const Api::SendAction &action) {
	const auto history = action.history;
	return HoldsReadOnSend(history)
		|| (ReadsOnActionOnly(history)
			&& !action.options.scheduled
			&& history->session().ephemeralMessages().isEphemeralBotReply(
				action.replyTo.messageId));
}

bool EphemeralMedia(const Api::SendAction &action, const QString &caption) {
	return !action.options.scheduled
		&& !action.options.shortcutId
		&& !action.options.welcomeTemplate
		&& action.history->session().ephemeralMessages().wouldSendMedia(
			action.history->peer,
			action.replyTo,
			caption);
}

void AfterSent(not_null<Main::Session*> session) {
	SendOfflineAfter(session, kOfflineAfterSent);
}

void AfterReaction(not_null<HistoryItem*> item) {
	const auto history = item->history();
	const auto settings = Get(&history->session());
	if ((ReadingException(history) == Exceptions::Choice::Default)
		&& (settings.options & Option::DontReadMessages)
		&& ReadsAfterAction(settings)) {
		// What ApiWrap::sendAction reads when a message is sent.
		const auto sublist = item->savedSublist();
		if (const auto topic = item->topic()) {
			topic->readTillEnd();
		} else if (sublist && sublist->parentChat()) {
			sublist->readTillEnd();
		} else if (!ReadsCommentsOnly(history, item->replyToTop())) {
			history->owner().histories().readInbox(history);
		}
	}
	SendOfflineAfter(&history->session(), kOfflineAfterReaction);
}

void ApplyToSend(Api::SendAction &action) {
	auto &options = action.options;
	const auto peer = action.history->peer;
	const auto settings = Get(&peer->session());
	if (!settings.useScheduledMessages
		|| !settings.active()
		|| peer->isSelf()
		|| peer->isMonoforum()
		|| peer->session().ephemeralMessages().isEphemeralBotReply(
			action.replyTo.messageId)
		|| peer->starsPerMessageChecked() > 0
		|| options.scheduled
		|| options.shortcutId
		|| options.price
		|| options.starsApproved
		|| options.suggest.exists
		|| options.ttlSeconds
		|| action.replaceMediaOf) {
		return;
	}
	options.scheduled = base::unixtime::now() + kScheduleDelay;
	options.tghubDelayed = true;
}

[[nodiscard]] bool HasEphemeral(
		const std::vector<not_null<HistoryItem*>> &items) {
	return ranges::any_of(items, [](not_null<HistoryItem*> item) {
		return item->isEphemeral();
	});
}

void ApplyToForward(
		Api::SendAction &action,
		const std::vector<not_null<HistoryItem*>> &items) {
	if (!HasEphemeral(items)) {
		ApplyToSend(action);
	}
}

void ApplyToShare(
		const std::vector<not_null<Data::Thread*>> &threads,
		const std::vector<not_null<HistoryItem*>> &items,
		Api::SendOptions &options) {
	if (threads.empty() || HasEphemeral(items)) {
		return;
	}
	auto delayed = Api::SendOptions();
	for (const auto &thread : threads) {
		auto action = Api::SendAction(thread, options);
		ApplyToSend(action);
		if (!action.options.tghubDelayed) {
			return;
		}
		delayed = action.options;
	}
	options = delayed;
}

bool SendsSilent(not_null<PeerData*> peer) {
	return Get(&peer->session()).sendsSilent();
}

Api::SendAction WithUpload(const Api::SendAction &action, int64 bytes) {
	auto result = action;
	if (result.options.tghubDelayed) {
		const auto megabytes = double(std::max(bytes, int64(0)))
			/ (1024. * 1024.);
		const auto upload = std::max(
			kUploadDelayMin,
			TimeId(std::ceil(megabytes * kUploadSecondsPerMegabyte)));
		result.options.scheduled = base::unixtime::now()
			+ kScheduleDelay
			+ upload
			+ 1;
	}
	return result;
}

Api::SendAction WithUpload(
		const Api::SendAction &action,
		const Ui::PreparedList &list) {
	if (ranges::any_of(list.files, &Ui::PreparedFile::ttlSeconds)) {
		auto result = action;
		if (result.options.tghubDelayed) {
			result.options.scheduled = 0;
			result.options.tghubDelayed = false;
		}
		return result;
	}
	auto bytes = int64(0);
	for (const auto &file : list.files) {
		bytes += file.size;
	}
	return WithUpload(action, bytes);
}

ManualRead::ManualRead() {
	++ManualReadDepth;
}

ManualRead::~ManualRead() {
	--ManualReadDepth;
}

bool ManualRead::Active() {
	return (ManualReadDepth > 0);
}

EphemeralSend::EphemeralSend(bool ephemeral) : _ephemeral(ephemeral) {
	if (_ephemeral) {
		++EphemeralSendDepth;
	}
}

EphemeralSend::~EphemeralSend() {
	if (_ephemeral) {
		--EphemeralSendDepth;
	}
}

bool EphemeralSend::Active() {
	return (EphemeralSendDepth > 0);
}

bool ReadsInList(HistoryView::Context context) {
	using Context = HistoryView::Context;
	return (context == Context::History)
		|| (context == Context::Replies)
		|| (context == Context::Monoforum)
		|| (context == Context::SavedSublist);
}

void AddReadUntilAction(
		not_null<Ui::PopupMenu*> menu,
		HistoryItem *item,
		Fn<void(not_null<HistoryItem*>)> markReadTill) {
	if (!item
		|| !item->isRegular()
		|| item->out()
		|| item->history()->peer->isSelf()
		|| !HoldsReads(item->history())) {
		return;
	}
	const auto session = &item->history()->session();
	if (const auto group = session->data().groups().find(item)) {
		for (const auto &part : group->items) {
			if (part->isRegular()) { // Not a kept deleted message.
				item = part;
			}
		}
	}
	const auto weak = base::make_weak(session);
	const auto itemId = item->fullId();
	menu->addAction(Text(Phrase::ReadUntil), [=] {
		const auto strong = weak.get();
		const auto item = strong
			? strong->data().message(itemId)
			: nullptr;
		if (item) {
			const auto manual = ManualRead();
			markReadTill(item);
		}
	}, &st::menuIconMarkRead);
}

} // namespace TGHub::Ghost
