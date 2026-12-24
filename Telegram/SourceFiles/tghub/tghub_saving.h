/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/flags.h"

class PeerData;

namespace Main {
class Session;
} // namespace Main

// Settings of "Message saving" (deleted and edited message history), kept
// for each account in its encrypted prefs. What they do is described in
// docs/spec/message-history.md of the TGHub repository.
namespace TGHub::Saving {

enum class Flag : uint32 {
	Deleted = (1U << 0),
	DeletedPrivate = (1U << 1),
	DeletedGroups = (1U << 2),
	DeletedChannels = (1U << 3),
	Edits = (1U << 4),
	EditsPrivate = (1U << 5),
	EditsGroups = (1U << 6),
	EditsChannels = (1U << 7),
	Media = (1U << 8),
	MediaPrivate = (1U << 9),
	MediaPrivateGroups = (1U << 10),
	MediaPublicGroups = (1U << 11),
	MediaPrivateChannels = (1U << 12),
	MediaPublicChannels = (1U << 13),
	Formatting = (1U << 14),
	Reactions = (1U << 15),
	Bots = (1U << 16),
	Icons = (1U << 17),
	Translucent = (1U << 18),
};
inline constexpr bool is_flag_type(Flag) { return true; }
using Flags = base::flags<Flag>;

inline constexpr auto kDefaultFlags = Flags(Flag::Deleted)
	| Flag::DeletedPrivate
	| Flag::DeletedGroups
	| Flag::DeletedChannels
	| Flag::Edits
	| Flag::EditsPrivate
	| Flag::EditsGroups
	| Flag::EditsChannels
	| Flag::Media
	| Flag::MediaPrivate
	| Flag::MediaPrivateGroups
	| Flag::MediaPrivateChannels
	| Flag::Formatting
	| Flag::Reactions
	| Flag::Bots
	| Flag::Icons;

// Chat types of the retention periods.
enum class Kind {
	Private,
	Groups,
	Channels,
};
inline constexpr auto kKinds = { Kind::Private, Kind::Groups, Kind::Channels };

// Retention in days, 0 keeps forever.
inline constexpr auto kRetentionChoices = { 0, 365, 90, 30, 7 };

struct Settings {
	Flags flags = kDefaultFlags;
	// Empty: no label. Any text, usually one of the offered emoji.
	QString deletedLabel = QString::fromUtf8("\xF0\x9F\xA7\xB9"); // Broom.
	// Empty: Telegram's own "edited".
	QString editedLabel;
	int retentionPrivate = 0;
	int retentionGroups = 0;
	int retentionChannels = 0;

	[[nodiscard]] int retention(Kind kind) const;
	void setRetention(Kind kind, int days);

	friend inline bool operator==(
		const Settings &,
		const Settings &) = default;
};

[[nodiscard]] Settings Get(not_null<Main::Session*> session);
[[nodiscard]] rpl::producer<Settings> Value(
	not_null<Main::Session*> session);
void Set(not_null<Main::Session*> session, const Settings &settings);

[[nodiscard]] Kind KindOf(not_null<PeerData*> peer);

// Whether a deleted or edited message of this chat is kept, and its media,
// with the exception of the chat (tghub_exceptions.h).
[[nodiscard]] bool SavesDeleted(not_null<PeerData*> peer);
[[nodiscard]] bool SavesEdits(not_null<PeerData*> peer);
[[nodiscard]] bool SavesMedia(not_null<PeerData*> peer);

// "Delete for everyone, keep for me": the general settings or "Always
// save", whatever else the exception of the chat says.
[[nodiscard]] bool KeepsForMe(not_null<PeerData*> peer);

// Of a chat that isn't loaded, with what is known of its type. If nothing
// is, only the switch of all chats and the exception count.
[[nodiscard]] bool SavesDeleted(
	not_null<PeerData*> peer,
	std::optional<Kind> kind);
[[nodiscard]] bool SavesEdits(
	not_null<PeerData*> peer,
	std::optional<Kind> kind);
[[nodiscard]] bool KeepsForMe(
	not_null<PeerData*> peer,
	std::optional<Kind> kind);

} // namespace TGHub::Saving
