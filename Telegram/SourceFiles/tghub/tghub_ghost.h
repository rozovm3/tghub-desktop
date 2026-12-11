/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/flags.h"

namespace Main {
class Session;
} // namespace Main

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

} // namespace TGHub::Ghost
