/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/flags.h"

class History;
class HistoryItem;

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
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
};
inline constexpr bool is_flag_type(Option) { return true; }
using Options = base::flags<Option>;

inline constexpr auto kAllOptions = std::array{
	Option::DontReadMessages,
	Option::DontReadStories,
	Option::DontSendOnline,
	Option::DontSendTyping,
};

[[nodiscard]] Options Get(not_null<Main::Session*> session);
[[nodiscard]] rpl::producer<Options> Value(not_null<Main::Session*> session);
void Set(not_null<Main::Session*> session, Options options);

// Hooks.

// SendProgressManager and emoji interactions: don't send this status.
// Speaking in a group call is never hidden.
[[nodiscard]] bool HidesTyping(not_null<Main::Session*> session);

// Updates::updateOnline: the app counts as not in use, so neither
// account.updateStatus(offline: false) nor its periodic repeats are sent,
// and no "offline" at start or quit either. Switching it on while the app
// is in use sends one "offline".
[[nodiscard]] bool HidesOnline(not_null<Main::Session*> session);

// Stories::markAsRead: the story is seen on this device only, neither
// stories.readStories nor stories.incrementStoryViews is sent.
[[nodiscard]] bool HidesStoryView(not_null<Main::Session*> session);

// ApiWrap::markContentsRead: a voice or round video message listened to
// is marked listened on this device only. View-once and timed media still
// report: their timers depend on it. Mentions, reactions and poll votes
// in other messages are reported as usual.
[[nodiscard]] bool HidesListen(not_null<HistoryItem*> item);

// Automatic reading (visible messages, new messages in an open chat,
// topic / comments / sublist): when true the read mark doesn't move and
// the chat honestly stays unread; shown notifications are dismissed.
[[nodiscard]] bool HoldsAutoRead(not_null<HistoryItem*> item);

// Sending or forwarding into a chat reads it in upstream: not in ghost.
[[nodiscard]] bool HoldsReadOnSend(not_null<History*> history);

// While alive, HoldsAutoRead() lets reading through: the "Read" action.
class ManualRead final {
public:
	ManualRead();
	~ManualRead();

	[[nodiscard]] static bool Active();

};

// "Read" in the message context menu: reads this message and everything
// above it, here and on the server. In an album: up to its last message.
void AddReadUntilAction(
	not_null<Ui::PopupMenu*> menu,
	HistoryItem *item,
	Fn<void(not_null<HistoryItem*>)> markReadTill);

} // namespace TGHub::Ghost
