/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_ghost.h"

#include "main/main_session.h"
#include "storage/storage_account.h"

namespace TGHub::Ghost {
namespace {

// One int in the account's encrypted prefs (Storage::Account::writePref):
// the bits of Options. Missing means all off.
constexpr auto kPrefKey = std::string_view("tghub_ghost_mode");

[[nodiscard]] rpl::event_stream<not_null<Main::Session*>> &Changes() {
	static auto result = rpl::event_stream<not_null<Main::Session*>>();
	return result;
}

[[nodiscard]] bool Has(not_null<Main::Session*> session, Option option) {
	return (Get(session) & option) != 0;
}

} // namespace

Options Get(not_null<Main::Session*> session) {
	const auto raw = session->local().readPref<int>(kPrefKey, 0);
	return Options::from_raw(uint32(raw));
}

rpl::producer<Options> Value(not_null<Main::Session*> session) {
	return rpl::single(
		Get(session)
	) | rpl::then(Changes().events(
	) | rpl::filter([=](not_null<Main::Session*> changed) {
		return (changed == session);
	}) | rpl::map([=] {
		return Get(session);
	}));
}

void Set(not_null<Main::Session*> session, Options options) {
	if (Get(session) == options) {
		return;
	}
	if (options) {
		session->local().writePref<int>(kPrefKey, int(options.value()));
	} else {
		session->local().clearPref(kPrefKey);
	}
	Changes().fire_copy(session);
}

bool HidesTyping(not_null<Main::Session*> session) {
	return Has(session, Option::DontSendTyping);
}

} // namespace TGHub::Ghost
