/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "tghub/tghub_sync_types.h"

// tghub-sync://join?h=<address>&id=<key of the server>&t=<token>
// tghub-sync://server?h=<address>&id=<key of the server>
namespace TGHub::Sync {

struct Link {
	QString address;
	Hash server = {};
	std::optional<Id> invite;

	friend inline bool operator==(const Link&, const Link&) = default;
};

[[nodiscard]] std::optional<Link> ParseLink(const QString &text);

} // namespace TGHub::Sync
