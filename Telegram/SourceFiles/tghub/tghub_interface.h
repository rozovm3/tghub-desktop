/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QJsonObject>

#include <atomic>

enum lngtag_count : int;

// Settings > TGHub > "Appearance" and "Behavior", see docs/spec/interface.md
// of the TGHub repository. One value for the whole app. The values are read
// from the memory and may be read from any thread, they are changed only
// from the main one. Loading and saving is in tghub_interface_data.
namespace TGHub::Interface {

enum class Option : uint32 {
	NoTails = (1U << 0),
	NoSideShare = (1U << 1),
	ForwardsCount = (1U << 2),
	OnlineDots = (1U << 3),
	PollResults = (1U << 4),
	Seconds = (1U << 5),
	ExactNumbers = (1U << 6),
	RelativeOnline = (1U << 7),
	HidePhone = (1U << 8),
	MenuCopyPhoto = (1U << 9),
	MenuSave = (1U << 10),
	MenuRepeat = (1U << 11),
	MenuClear = (1U << 12),
	MenuEditHistory = (1U << 13),
	MenuReport = (1U << 14),
	MenuDetails = (1U << 15),
	InstantNotifications = (1U << 16),
};

// "Menu items N/7", in the order of the list.
inline constexpr auto kMenuOptions = std::array{
	Option::MenuCopyPhoto,
	Option::MenuSave,
	Option::MenuRepeat,
	Option::MenuClear,
	Option::MenuEditHistory,
	Option::MenuReport,
	Option::MenuDetails,
};

// "Show ID and DC".
enum class PeerIds {
	Hidden = 0,
	TelegramApi = 1,
	BotApi = 2,
};

// All the values, in one place. TGHub Sync may read and write them here by
// the keys, that are the same on all the platforms.
class Store final {
public:
	[[nodiscard]] static Store &Instance();

	[[nodiscard]] bool has(Option option) const;
	void set(Option option, bool enabled);
	[[nodiscard]] rpl::producer<Option> changes() const;

	[[nodiscard]] PeerIds peerIds() const;
	void setPeerIds(PeerIds value);
	[[nodiscard]] rpl::producer<PeerIds> peerIdsChanges() const;

	[[nodiscard]] rpl::producer<> anyChanges() const;

	// Unknown keys and values of a wrong type are ignored in apply().
	[[nodiscard]] QJsonObject values() const;
	void apply(const QJsonObject &values);

private:
	Store();

	std::atomic<uint32> _options;
	std::atomic<PeerIds> _peerIds = PeerIds::TelegramApi;
	rpl::event_stream<Option> _changes;
	rpl::event_stream<PeerIds> _peerIdsChanges;

};

// Shortcuts to the store.
[[nodiscard]] bool Has(Option option);
void Set(Option option, bool enabled);
[[nodiscard]] rpl::producer<bool> Value(Option option);
[[nodiscard]] rpl::producer<Option> Changes();

[[nodiscard]] PeerIds ShownPeerIds();
void SetShownPeerIds(PeerIds value);
[[nodiscard]] rpl::producer<PeerIds> ShownPeerIdsValue();
[[nodiscard]] rpl::producer<PeerIds> ShownPeerIdsChanges();

// The short time of the system format, with seconds if they are on.
[[nodiscard]] QString FormatTime(const QTime &time);
[[nodiscard]] QString FormatTimeWithSeconds(const QTime &time);

// Ui::FormatDateTime with the time as above.
[[nodiscard]] QString FormatDateTime(const QDateTime &date);

// Lang::FormatCountToShort or the whole number.
[[nodiscard]] QString FormatCount(int64 count);

// A number that is shown officially as is, with separators if it is exact.
[[nodiscard]] QString FormatWholeCount(int64 count);

// The same for phrases with a number: instead of lt_count_short, lt_count.
[[nodiscard]] lngtag_count ShortCountTag();
[[nodiscard]] lngtag_count WholeCountTag();

} // namespace TGHub::Interface
