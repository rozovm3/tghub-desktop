/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

class History;
class HistoryItem;

namespace Data {
class RepliesList;
} // namespace Data

namespace Main {
class Session;
} // namespace Main

// Ghost Mode v1.1 "Hide read locally" (docs/spec/ghost-mode.md): while
// Ghost Mode holds reads back, what the user has seen looks read here and
// only here. The read state, its sync and every request stay as they are;
// this changes what the interface shows.
//
// For a chat, a forum topic or the comments of a post (a root id, zero for
// the chat itself) we keep:
// - till: the newest incoming message shown when upstream would have read
//   it (it only grows);
// - hidden: how many of the unread messages the server counts are at or
//   before it. The interface shows unread - hidden.
// Reads always go from the oldest unread message on, so when the server
// count drops by N (a read here, elsewhere, "Read"), N fewer are hidden;
// when it grows, new messages came after the mark and show as usual. The
// marks live in the account's encrypted prefs, as our settings do.
//
// The chat list totals (folders, archive, taskbar and tray badge) are
// sums kept by deltas of each chat's state, so every change of what a
// chat shows happens inside upstream's unread state notifier.
namespace TGHub::HideRead {

// Main::Session constructor, before any chat is in the chat list: loads
// the marks, so the totals count them from the start.
void Start(not_null<Main::Session*> session);

// Upstream would have read up to this shown message but Ghost Mode held
// it (Histories::readInboxTill, readInboxOnNewMessage). Applied on the
// next main loop iteration, outside of any unread state change.
void Seen(not_null<HistoryItem*> item);

// The same in a forum topic or comments (RepliesList::readTill).
void Seen(
	not_null<Data::RepliesList*> replies,
	not_null<History*> history,
	MsgId rootId,
	not_null<HistoryItem*> item);

// The unread count to show for the server's count.
[[nodiscard]] int Shown(not_null<const History*> history, int unread);
[[nodiscard]] int Shown(
	not_null<const History*> history,
	MsgId rootId,
	int unread);

// Messages up to the result look read: the unread bar goes after it, the
// chat opens after it.
[[nodiscard]] MsgId ReadTill(
	not_null<const History*> history,
	MsgId serverReadTill);
[[nodiscard]] MsgId ReadTill(
	not_null<const History*> history,
	MsgId rootId,
	MsgId serverReadTill);

// The server's unread count is about to become count: History::
// setUnreadCount (inside its notifier) and RepliesList::setUnreadCount.
void UnreadCountChanging(
	not_null<const History*> history,
	MsgId rootId,
	int count);

// Fires when Shown() of a topic or comments may have changed for another
// reason than its server count: a new mark, "Don't read messages" turned
// on or off. Starts with a value, for rpl::combine.
[[nodiscard]] rpl::producer<> ShownValue(
	not_null<const History*> history,
	MsgId rootId);

} // namespace TGHub::HideRead
