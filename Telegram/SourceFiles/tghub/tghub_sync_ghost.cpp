/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_ghost.h"

namespace TGHub::Sync {

using Ghost::Option;
using Ghost::Options;

GhostPassed PassedFrom(
		const Ghost::Settings &was,
		const Ghost::Settings &now,
		bool everywhere,
		bool bySwitch) {
	auto result = GhostPassed{ .on = now.options & ~was.options };
	const auto off = was.options & ~now.options;
	if (bySwitch && !off) {
		result.on |= now.options & ~now.locked;
	}
	if (everywhere) {
		result.off = off;
	}
	return result;
}

GhostTurnedOff::GhostTurnedOff(Options waiting) : _waiting(waiting) {
}

Options GhostTurnedOff::waiting() const {
	return _waiting;
}

Ghost::Settings GhostTurnedOff::came(
		Ghost::Settings here,
		Option option,
		bool on,
		bool repeated) {
	if (on) {
		_waiting &= ~Options(option);
		here.options |= option;
	} else if (!repeated
		&& (here.options & option)
		&& !(here.locked & option)) {
		_waiting |= option;
	}
	return here;
}

void GhostTurnedOff::changedHere(
		const Ghost::Settings &was,
		const Ghost::Settings &now) {
	_waiting &= ~(was.options ^ now.options);
}

void GhostTurnedOff::unset(Option option) {
	_waiting &= ~Options(option);
}

auto GhostTurnedOff::take(Ghost::Settings here, bool windowOpen) -> Taken {
	if (!windowOpen) {
		return { here };
	}
	const auto off = base::take(_waiting) & here.options & ~here.locked;
	here.options &= ~off;
	return { here, off };
}

} // namespace TGHub::Sync
