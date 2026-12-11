/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_ghost.h"

#include "api/api_updates.h"
#include "apiwrap.h"
#include "base/weak_ptr.h"
#include "core/application.h"
#include "data/data_groups.h"
#include "data/data_histories.h"
#include "data/data_media_types.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "tghub/tghub_lang.h"
#include "ui/widgets/popup_menu.h"
#include "window/notifications_manager.h"
#include "styles/style_menu_icons.h"

namespace TGHub::Ghost {
namespace {

// One int in the account's encrypted prefs (Storage::Account::writePref):
// the bits of Options. Missing means all off.
constexpr auto kPrefKey = std::string_view("tghub_ghost_mode");

int ManualReadDepth = 0;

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
	const auto was = Get(session);
	if (was == options) {
		return;
	}
	if (options) {
		session->local().writePref<int>(kPrefKey, int(options.value()));
	} else {
		session->local().clearPref(kPrefKey);
	}
	Changes().fire_copy(session);

	const auto online = Option::DontSendOnline;
	if ((was & online) != (options & online)) {
		// Switched on while the app is in use: one "offline" goes out.
		// Switched off: "online" goes out as usual if the app is in use.
		session->api().updates().updateOnline();
	}
}

bool HidesTyping(not_null<Main::Session*> session) {
	return Has(session, Option::DontSendTyping);
}

bool HidesOnline(not_null<Main::Session*> session) {
	return Has(session, Option::DontSendOnline);
}

bool HidesStoryView(not_null<Main::Session*> session) {
	return Has(session, Option::DontReadStories);
}

bool HidesListen(not_null<HistoryItem*> item) {
	if (!Has(&item->history()->session(), Option::DontReadMessages)
		|| !item->isIncomingUnreadMedia()) {
		return false;
	}
	const auto media = item->media();
	return !(media && media->ttlSeconds()) && !item->ttlDestroyAt();
}

bool HoldsAutoRead(not_null<HistoryItem*> item) {
	const auto history = item->history();
	if (!Has(&history->session(), Option::DontReadMessages)
		|| ManualRead::Active()) {
		return false;
	}
	if (!item->isRegular()) {
		// Local only messages never reach the server.
		history->owner().histories().readClientSideMessage(item);
	}
	auto &notifications = Core::App().notifications();
	if (const auto topic = item->topic()) {
		notifications.clearIncomingFromTopic(topic);
	}
	if (const auto sublist = item->savedSublist()) {
		notifications.clearIncomingFromSublist(sublist);
	}
	notifications.clearIncomingFromHistory(history);
	return true;
}

bool HoldsReadOnSend(not_null<History*> history) {
	return Has(&history->session(), Option::DontReadMessages);
}

ManualRead::ManualRead() {
	++ManualReadDepth;
}

ManualRead::~ManualRead() {
	--ManualReadDepth;
}

bool ManualRead::Active() {
	return (ManualReadDepth > 0);
}

void AddReadUntilAction(
		not_null<Ui::PopupMenu*> menu,
		HistoryItem *item,
		Fn<void(not_null<HistoryItem*>)> markReadTill) {
	if (!item
		|| !item->isRegular()
		|| item->out()
		|| item->history()->peer->isSelf()
		|| !Has(&item->history()->session(), Option::DontReadMessages)) {
		return;
	}
	const auto session = &item->history()->session();
	if (const auto group = session->data().groups().find(item)) {
		item = group->items.back();
	}
	const auto weak = base::make_weak(session);
	const auto itemId = item->fullId();
	menu->addAction(Text(Phrase::ReadUntil), [=] {
		const auto strong = weak.get();
		const auto item = strong
			? strong->data().message(itemId)
			: nullptr;
		if (item) {
			const auto manual = ManualRead();
			markReadTill(item);
		}
	}, &st::menuIconMarkRead);
}

} // namespace TGHub::Ghost
