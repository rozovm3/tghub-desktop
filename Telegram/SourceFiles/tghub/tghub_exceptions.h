/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
} // namespace Ui

// Exceptions for one chat (docs/spec/chat-exceptions.md): message saving,
// reading and typing statuses, each by default, never or always. Kept for
// each account in its encrypted prefs, a chat while any of them isn't
// default. Only for the chat as a whole, never in Saved Messages.
namespace TGHub::Exceptions {

enum class Kind : uchar {
	Saving,
	Reading,
	Typing,
};

enum class Choice : uchar {
	Default,
	Never,
	Always,
};

[[nodiscard]] Choice Get(
	not_null<Main::Session*> session,
	PeerId peer,
	Kind kind);
[[nodiscard]] Choice Get(not_null<PeerData*> peer, Kind kind);
void Set(not_null<PeerData*> peer, Kind kind, Choice choice);

// For TGHub Sync: everything that isn't default, and a chat that may be not
// known here yet.
struct Exception {
	PeerId peer = 0;
	Kind kind = Kind::Saving;
	Choice choice = Choice::Default;
};
[[nodiscard]] std::vector<Exception> All(not_null<Main::Session*> session);
void Set(
	not_null<Main::Session*> session,
	PeerId peer,
	Kind kind,
	Choice choice);

// Fires with the account whose exceptions changed.
[[nodiscard]] rpl::producer<not_null<Main::Session*>> Changes();

// Whether the chat menu offers this exception for the chat.
[[nodiscard]] bool Allowed(not_null<PeerData*> peer, Kind kind);

// "Saving", "Reading" and "Typing" with their current choices, each with a
// submenu of the three choices.
void FillMenu(not_null<Ui::PopupMenu*> menu, not_null<PeerData*> peer);

} // namespace TGHub::Exceptions
