/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "tghub/tghub_ghost.h"

// Ghost Mode between the devices of one person, without the application:
// docs/spec/sync-clients.md of the TGHub repository. It is about the options
// of the "Ghost Mode" switch, the other ones only become more private.
namespace TGHub::Sync {

// What the other devices are told of a change made here.
struct GhostPassed {
	Ghost::Options on;
	Ghost::Options off;

	friend inline bool operator==(
		const GhostPassed&,
		const GhostPassed&) = default;
};

// Turning on is for all devices, also if the option is on for all of them
// already: one may have turned it off for itself. The switch says that of
// all its options.
[[nodiscard]] GhostPassed PassedFrom(
	const Ghost::Settings &was,
	const Ghost::Settings &now,
	bool everywhere,
	bool bySwitch);

// What another device has turned off waits here for the open window: until
// it is shown to the person, the more private value stays.
class GhostTurnedOff final {
public:
	explicit GhostTurnedOff(Ghost::Options waiting = {});

	[[nodiscard]] Ghost::Options waiting() const;

	// Returns the settings of this device after it. "Repeated" is what was
	// decided before: the device was just connected and catches up, or the
	// engine tells the whole state once more.
	[[nodiscard]] Ghost::Settings came(
		Ghost::Settings here,
		Ghost::Option option,
		bool on,
		bool repeated);

	// The last word about these options was said here.
	void changedHere(const Ghost::Settings &was, const Ghost::Settings &now);

	// Nobody has set it any more: what is here stays.
	void unset(Ghost::Option option);

	struct Taken {
		Ghost::Settings settings;
		Ghost::Options off; // To be shown, with a way back.
	};
	[[nodiscard]] Taken take(Ghost::Settings here, bool windowOpen);

private:
	Ghost::Options _waiting;

};

} // namespace TGHub::Sync
