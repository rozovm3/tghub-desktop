/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_link.h"

#include "tghub/tghub_sync_network.h"
#include "base/basic_types.h"

#include <QtCore/QStringView>

namespace TGHub::Sync {
namespace {

// Longer than any such link: an address has 255 characters at most.
constexpr auto kMaxLink = 1024;

template <std::size_t Size>
[[nodiscard]] std::optional<Fixed<Size>> ParseBytes(QStringView value) {
	const auto bytes = QByteArray::fromBase64Encoding(
		value.toLatin1(),
		QByteArray::Base64UrlEncoding
			| QByteArray::OmitTrailingEquals
			| QByteArray::AbortOnBase64DecodingErrors);
	if (!bytes || bytes.decoded.size() != qsizetype(Size)) {
		return std::nullopt;
	}
	// One way to write it only: no spare bits, no "=".
	const auto again = bytes.decoded.toBase64(
		QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
	if (QString::fromLatin1(again) != value) {
		return std::nullopt;
	}
	auto result = Fixed<Size>();
	std::copy(
		bytes.decoded.begin(),
		bytes.decoded.end(),
		reinterpret_cast<char*>(result.data()));
	return result;
}

} // namespace

std::optional<Link> ParseLink(const QString &text) {
	const auto link = QStringView(text).trimmed();
	if (link.size() > kMaxLink) {
		return std::nullopt;
	}
	const auto begins = [&](const QString &prefix) {
		return link.startsWith(prefix, Qt::CaseInsensitive)
			? link.mid(prefix.size())
			: QStringView();
	};
	const auto join = begins(u"tghub-sync://join?"_q);
	const auto fields = !join.isEmpty()
		? join
		: begins(u"tghub-sync://server?"_q);
	if (fields.isEmpty()) {
		return std::nullopt;
	}
	auto address = std::optional<QString>();
	auto server = std::optional<Hash>();
	auto invite = std::optional<Id>();
	for (const auto &field : fields.split('&')) {
		const auto at = field.indexOf('=');
		const auto name = (at < 0) ? field : field.first(at);
		const auto value = (at < 0) ? QStringView() : field.sliced(at + 1);
		if (name == u"h"_q) {
			if (address || !ValidAddress(value.toString())) {
				return std::nullopt;
			}
			address = value.toString();
		} else if (name == u"id"_q) {
			if (server || !(server = ParseBytes<32>(value))) {
				return std::nullopt;
			}
		} else if (name == u"t"_q) {
			if (invite || !(invite = ParseBytes<16>(value))) {
				return std::nullopt;
			}
		}
	}
	if (join.isEmpty()) {
		invite = std::nullopt;
	} else if (!invite) {
		return std::nullopt;
	}
	if (!address || !server) {
		return std::nullopt;
	}
	return Link{ *address, *server, invite };
}

} // namespace TGHub::Sync
