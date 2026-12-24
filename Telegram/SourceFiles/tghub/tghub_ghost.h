/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/flags.h"
#include "data/data_msg_id.h"
#include "data/data_peer_id.h"

class History;
class HistoryItem;
class PeerData;

namespace Api {
struct SendAction;
struct SendOptions;
} // namespace Api

namespace Data {
class RepliesList;
class Thread;
} // namespace Data

namespace HistoryView {
enum class Context : char;
} // namespace HistoryView

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
struct PreparedList;
} // namespace Ui

// TGHub Ghost Mode: the settings and the checks the hooks in upstream code
// ask. Stored per account in the account's encrypted prefs, all off by
// default: with nothing switched on the client behaves exactly as upstream.
// Behaviour and tests: docs/spec/ghost-mode.md in the TGHub repository.
namespace TGHub::Ghost {

enum class Option : uint32 {
	// Automatic read marks and voice / video message listens aren't sent.
	DontReadMessages = (1U << 0),
	// Story views aren't sent.
	DontReadStories = (1U << 1),
	// Using the app doesn't set the account online.
	DontSendOnline = (1U << 2),
	// No "typing..." style status is sent.
	DontSendTyping = (1U << 3),
	// After a delivered message or a sent reaction one "offline" goes out.
	// Only together with DontSendOnline.
	SendOfflineAfterOnline = (1U << 4),
};
inline constexpr bool is_flag_type(Option) { return true; }
using Options = base::flags<Option>;

inline constexpr auto kAllOptions = std::array{
	Option::DontReadMessages,
	Option::DontReadStories,
	Option::DontSendOnline,
	Option::DontSendTyping,
	Option::SendOfflineAfterOnline,
};

enum class SendWithoutSound {
	Never = 0,
	InGhostMode = 1,
	Always = 2,
};

struct Settings {
	// The options of the "Ghost Mode" switch.
	Options options;
	// Options the switch leaves alone.
	Options locked;
	// While reads are held back, sending a message or a reaction to a chat
	// reads it up to its newest message.
	bool readAfterAction = true;
	// While Ghost Mode is on, messages go out scheduled a few seconds ahead.
	bool useScheduledMessages = false;
	SendWithoutSound sendWithoutSound = SendWithoutSound::Never;
	// Opening stories with DontReadStories off asks whether to send views.
	bool suggestForStories = false;

	// Every option that isn't locked is on, and at least one option is.
	[[nodiscard]] bool active() const;
	// What the switch does: every option that isn't locked takes the value.
	[[nodiscard]] Settings withGhostMode(bool enabled) const;
	[[nodiscard]] bool sendsSilent() const;

	friend inline bool operator==(
		const Settings &,
		const Settings &) = default;
};

[[nodiscard]] Settings Get(not_null<Main::Session*> session);
[[nodiscard]] rpl::producer<Settings> Value(
	not_null<Main::Session*> session);
void Set(not_null<Main::Session*> session, const Settings &settings);

// The same by another device, for TGHub Sync. By itself it sends nothing to
// Telegram: neither "online" nor a read until the person does something
// after this time, in which they may still take it back.
void SetQuietly(
	not_null<Main::Session*> session,
	const Settings &settings,
	crl::time quiet);

// Fires when the settings of any account change.
[[nodiscard]] rpl::producer<> Changed();

// Hooks.

// SendProgressManager and emoji interactions: don't send this status to
// this chat, by DontSendTyping or the chat's exception. Speaking in a
// group call is never hidden.
[[nodiscard]] bool HidesTyping(not_null<PeerData*> peer);

// Reads of this chat are held back: by DontReadMessages, or by the chat's
// exception, "never read" or "always read" (tghub_exceptions.h). Every
// check about reading messages below goes by this.
[[nodiscard]] bool HoldsReads(not_null<Main::Session*> session, PeerId peer);
[[nodiscard]] bool HoldsReads(not_null<const History*> history);

// Updates::updateOnline: the app counts as not in use, so neither
// account.updateStatus(offline: false) nor its periodic repeats are sent,
// and no "offline" at start or quit either. Switching it on while the app
// is in use sends one "offline".
[[nodiscard]] bool HidesOnline(not_null<Main::Session*> session);

// Stories::markAsRead: the story is seen on this device only, neither
// stories.readStories nor stories.incrementStoryViews is sent.
[[nodiscard]] bool HidesStoryView(not_null<Main::Session*> session);

// Ghost Mode v1.1 "Hide read locally" (tghub_hide_read.h): always while
// reads of the chat are held back, with no switch of its own, as in AyuGram.
[[nodiscard]] bool HidesReadLocally(
	not_null<Main::Session*> session,
	PeerId peer);

// ApiWrap::markContentsRead: a voice or round video message listened to
// is marked listened on this device only. View-once and timed media still
// report: their timers depend on it. Mentions, reactions and poll votes
// in other messages are reported as usual.
[[nodiscard]] bool HidesListen(not_null<HistoryItem*> item);

// Automatic reading (visible messages, new messages in an open chat,
// topic / comments / sublist): when true the read mark doesn't move and
// the chat honestly stays unread; shown notifications are dismissed.
[[nodiscard]] bool HoldsAutoRead(not_null<HistoryItem*> item);

// Sending or forwarding into a chat reads it in upstream: in ghost only
// with "Read on interaction" (on by default), never with "never read".
[[nodiscard]] bool HoldsReadOnSend(not_null<History*> history);
// The same for a message being sent, which may be a reply to an ephemeral
// message of a bot: that is ephemeral too and doesn't read the chat.
[[nodiscard]] bool HoldsReadOnSend(const Api::SendAction &action);
// Would the media with this caption go as an ephemeral message to a bot.
[[nodiscard]] bool EphemeralMedia(
	const Api::SendAction &action,
	const QString &caption);

// "Go offline automatically": a sent message or reaction shows the account
// online, so one account.updateStatus(offline: true) follows it, once per
// burst of actions, never on a timer of its own. Only while the app itself
// doesn't send "online" (DontSendOnline): its own repeats would fight this.

// Histories::sendPreparedMessage: the server took a message.
void AfterSent(not_null<Main::Session*> session);

// Reactions::send: a reaction is being sent (not taken back). With "Read
// on interaction" it also reads the chat up to its newest message, as
// sending a message does.
void AfterReaction(not_null<HistoryItem*> item);

// "Use scheduled messages": while Ghost Mode is on, a message sent from the
// message field (HistoryWidget / ChatWidget::prepareSendAction) or as a
// reply to a notification goes out scheduled 12 s ahead, marked with
// SendOptions::tghubDelayed, so sending it doesn't show the account online.
// Not in Saved Messages, channel direct messages, for a reply to an
// ephemeral bot message, paid messages, already scheduled ones, quick
// replies and view-once media. An ephemeral command message to a bot is
// sent by EphemeralMessages before scheduling is looked at.
void ApplyToSend(Api::SendAction &action);

// ApiWrap::forwardMessages (the Forward box, a forward draft): the same,
// unless an ephemeral message is forwarded.
void ApplyToForward(
	Api::SendAction &action,
	const std::vector<not_null<HistoryItem*>> &items);

// The share box (ShareBox::DefaultForwardCallback): its options go to every
// chosen chat, so they are delayed when every one of them would be.
void ApplyToShare(
	const std::vector<not_null<Data::Thread*>> &threads,
	const std::vector<not_null<HistoryItem*>> &items,
	Api::SendOptions &options);

// ShouldSendSilent, which every way of sending asks: "Send without sound",
// never / in Ghost Mode / always. A choice made when sending wins.
[[nodiscard]] bool SendsSilent(not_null<PeerData*> peer);

// ApiWrap::sendFiles / sendFile / sendVoiceMessage: a delayed message with
// an upload waits 12 s + max(6 s, 0.7 s a megabyte) + 1 s. View-once
// media aren't delayed: they can't be scheduled.
[[nodiscard]] Api::SendAction WithUpload(
	const Api::SendAction &action,
	int64 bytes);
[[nodiscard]] Api::SendAction WithUpload(
	const Api::SendAction &action,
	const Ui::PreparedList &list);

// While alive, HoldsAutoRead() and HoldsReadOnSend() let reading through:
// the "Read" action and "Mark as read" in a notification.
class ManualRead final {
public:
	ManualRead();
	~ManualRead();

	[[nodiscard]] static bool Active();

};

// A message list of this kind reads what it shows: the chat, a topic,
// comments, a channel's direct messages. Not pinned messages, polls,
// previews, scheduled messages and the like, where "Read" would do nothing.
[[nodiscard]] bool ReadsInList(HistoryView::Context context);

// "Read on interaction" in the comments of a channel post reads only that
// thread, not the whole discussion group. Lists of comments open in some
// window register here; ReadsCommentsOnly reads those of the thread and
// says whether it did. With inThread (the action was in that thread) it
// never leaves the group to be read whole: without an open list it reads
// the thread up to its last known comment, or nothing.
void CommentsOpened(not_null<Data::RepliesList*> list);
[[nodiscard]] bool ReadsCommentsOnly(
	not_null<History*> history,
	MsgId rootId,
	bool inThread = false);

// While alive and made with true, the message being sent is an ephemeral
// one to a bot: "Read on interaction" doesn't read the chat for it.
class EphemeralSend final {
public:
	explicit EphemeralSend(bool ephemeral);
	~EphemeralSend();

	[[nodiscard]] static bool Active();

private:
	const bool _ephemeral = false;

};

// "Read" in the message context menu: reads this message and everything
// above it, here and on the server. In an album: up to its last message.
void AddReadUntilAction(
	not_null<Ui::PopupMenu*> menu,
	HistoryItem *item,
	Fn<void(not_null<HistoryItem*>)> markReadTill);

} // namespace TGHub::Ghost
