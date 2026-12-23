/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_interface.h"

#include "lang/lang_keys.h"

#include <QtCore/QLocale>

namespace TGHub::Interface {
namespace {

constexpr auto kDefaultOptions = uint32(0)
	| uint32(Option::NoTails)
	| uint32(Option::NoSideShare)
	| uint32(Option::ForwardsCount)
	| uint32(Option::OnlineDots)
	| uint32(Option::PollResults)
	| uint32(Option::Seconds)
	| uint32(Option::ExactNumbers)
	| uint32(Option::MenuCopyPhoto)
	| uint32(Option::MenuSave)
	| uint32(Option::MenuEditHistory)
	| uint32(Option::MenuReport)
	| uint32(Option::MenuDetails)
	| uint32(Option::InstantNotifications);

struct Key {
	Option option;
	const char *name = nullptr;
};

// The names are the same on all the platforms, see "Keys" in the spec.
constexpr auto kKeys = std::array{
	Key{ Option::NoTails, "removeMessageTail" },
	Key{ Option::NoSideShare, "hideShareButton" },
	Key{ Option::ForwardsCount, "showForwardCount" },
	Key{ Option::OnlineDots, "showOnlineIndicator" },
	Key{ Option::PollResults, "pollResultsBeforeVoting" },
	Key{ Option::Seconds, "timeWithSeconds" },
	Key{ Option::ExactNumbers, "exactNumbers" },
	Key{ Option::RelativeOnline, "relativeLastSeen" },
	Key{ Option::HidePhone, "hidePhoneNumber" },
	Key{ Option::MenuCopyPhoto, "menuCopyPhoto" },
	Key{ Option::MenuSave, "menuSave" },
	Key{ Option::MenuRepeat, "menuRepeat" },
	Key{ Option::MenuClear, "menuClear" },
	Key{ Option::MenuEditHistory, "menuEditHistory" },
	Key{ Option::MenuReport, "menuReport" },
	Key{ Option::MenuDetails, "menuDetails" },
	Key{ Option::InstantNotifications, "notificationsWithoutDelay" },
};
constexpr auto kPeerIdsKey = "showIdAndDc";

// "HH:mm" to "HH:mm:ss", "h:mm AP" to "h:mm:ss AP".
[[nodiscard]] QString AddSeconds(const QString &format) {
	auto quoted = false;
	auto hoursEnd = -1;
	auto minutesFrom = -1;
	auto minutesTill = -1;
	for (auto i = 0, size = int(format.size()); i != size; ++i) {
		const auto ch = format[i];
		if (ch == '\'') {
			quoted = !quoted;
		} else if (quoted) {
			continue;
		} else if (ch == 's') {
			return format;
		} else if (ch.toLower() == 'h') {
			hoursEnd = i + 1;
		} else if (ch == 'm') {
			if (minutesFrom < 0) {
				minutesFrom = i;
			}
			minutesTill = i + 1;
		}
	}
	if (minutesTill < 0) {
		return format;
	}
	const auto separator = (hoursEnd >= 0 && minutesFrom == hoursEnd + 1)
		? format[hoursEnd]
		: QChar(':');
	return format.mid(0, minutesTill)
		+ separator
		+ u"ss"_q
		+ format.mid(minutesTill);
}

} // namespace

Store::Store() : _options(kDefaultOptions) {
}

Store &Store::Instance() {
	static auto result = Store();
	return result;
}

bool Store::has(Option option) const {
	return (_options.load(std::memory_order_relaxed) & uint32(option)) != 0;
}

void Store::set(Option option, bool enabled) {
	if (has(option) == enabled) {
		return;
	} else if (enabled) {
		_options.fetch_or(uint32(option));
	} else {
		_options.fetch_and(~uint32(option));
	}
	_changes.fire_copy(option);
}

rpl::producer<Option> Store::changes() const {
	return _changes.events();
}

PeerIds Store::peerIds() const {
	return _peerIds.load(std::memory_order_relaxed);
}

void Store::setPeerIds(PeerIds value) {
	if (_peerIds.exchange(value) != value) {
		_peerIdsChanges.fire_copy(value);
	}
}

rpl::producer<PeerIds> Store::peerIdsChanges() const {
	return _peerIdsChanges.events();
}

rpl::producer<> Store::anyChanges() const {
	return rpl::merge(
		changes() | rpl::to_empty,
		peerIdsChanges() | rpl::to_empty);
}

QJsonObject Store::values() const {
	auto result = QJsonObject();
	for (const auto &key : kKeys) {
		result.insert(QLatin1String(key.name), has(key.option));
	}
	result.insert(QLatin1String(kPeerIdsKey), int(peerIds()));
	return result;
}

void Store::apply(const QJsonObject &values) {
	for (const auto &key : kKeys) {
		const auto value = values.value(QLatin1String(key.name));
		if (value.isBool()) {
			set(key.option, value.toBool());
		}
	}
	const auto ids = values.value(QLatin1String(kPeerIdsKey)).toInt(-1);
	if (ids >= int(PeerIds::Hidden) && ids <= int(PeerIds::BotApi)) {
		setPeerIds(PeerIds(ids));
	}
}

bool Has(Option option) {
	return Store::Instance().has(option);
}

void Set(Option option, bool enabled) {
	Store::Instance().set(option, enabled);
}

rpl::producer<bool> Value(Option option) {
	return rpl::single(option) | rpl::then(
		Changes()
	) | rpl::filter([=](Option changed) {
		return (changed == option);
	}) | rpl::map([=] {
		return Has(option);
	});
}

rpl::producer<Option> Changes() {
	return Store::Instance().changes();
}

PeerIds ShownPeerIds() {
	return Store::Instance().peerIds();
}

void SetShownPeerIds(PeerIds value) {
	Store::Instance().setPeerIds(value);
}

rpl::producer<PeerIds> ShownPeerIdsValue() {
	return rpl::single(ShownPeerIds()) | rpl::then(ShownPeerIdsChanges());
}

rpl::producer<PeerIds> ShownPeerIdsChanges() {
	return Store::Instance().peerIdsChanges();
}

QString FormatTime(const QTime &time) {
	return Has(Option::Seconds)
		? FormatTimeWithSeconds(time)
		: QLocale().toString(time, QLocale::ShortFormat);
}

QString FormatTimeWithSeconds(const QTime &time) {
	const auto locale = QLocale();
	return locale.toString(
		time,
		AddSeconds(locale.timeFormat(QLocale::ShortFormat)));
}

QString FormatDateTime(const QDateTime &date) {
	const auto today = QDate::currentDate();
	const auto time = FormatTime(date.time());
	if (date.date() == today) {
		return tr::lng_mediaview_today(tr::now, lt_time, time);
	} else if (date.date().addDays(1) == today) {
		return tr::lng_mediaview_yesterday(tr::now, lt_time, time);
	}
	return tr::lng_mediaview_date_time(
		tr::now,
		lt_date,
		QLocale().toString(date.date(), QLocale::ShortFormat),
		lt_time,
		time);
}

QString FormatCount(int64 count) {
	return Has(Option::ExactNumbers)
		? Lang::FormatCountDecimal(count)
		: Lang::FormatCountToShort(count).string;
}

QString FormatWholeCount(int64 count) {
	return Has(Option::ExactNumbers)
		? Lang::FormatCountDecimal(count)
		: QString::number(count);
}

lngtag_count ShortCountTag() {
	return Has(Option::ExactNumbers) ? lt_count_decimal : lt_count_short;
}

lngtag_count WholeCountTag() {
	return Has(Option::ExactNumbers) ? lt_count_decimal : lt_count;
}

} // namespace TGHub::Interface
