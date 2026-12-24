/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"

namespace TGHub::MessageHistory {

// The numbers are on the disk.
enum class UsageKind : uchar {
	Photo,
	Video,
	File,
	Voice,
	Music,
	Gif,
	Text,
};
inline constexpr auto kUsageKindCount = 7;

} // namespace TGHub::MessageHistory
