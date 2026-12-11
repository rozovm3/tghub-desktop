/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_menus.h"

#include "core/application.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "tghub/tghub_ghost.h"
#include "tghub/tghub_lang.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"
#include "styles/style_window.h"

namespace TGHub {
namespace {

[[nodiscard]] Main::Session *ActiveSession() {
	return Core::App().domain().started()
		? Core::App().activeAccount().maybeSession()
		: nullptr;
}

} // namespace

void AddMainMenuToggle(
		not_null<Ui::VerticalLayout*> menu,
		not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	const auto button = Settings::AddButtonWithIcon(
		menu,
		Value(Phrase::GhostMode),
		st::mainMenuButton,
		{ &st::menuIconStealth });
	button->toggleOn(Ghost::Value(
		session
	) | rpl::map([](const Ghost::Settings &settings) {
		return settings.active();
	}));
	button->toggledChanges(
	) | rpl::filter([=](bool toggled) {
		return (toggled != Ghost::Get(session).active());
	}) | rpl::on_next([=] {
		Ghost::Toggle(session);
	}, button->lifetime());
}

rpl::producer<QString> TrayToggleText(rpl::producer<> updates) {
	return rpl::merge(
		std::move(updates),
		Ghost::Changed()
	) | rpl::map([] {
		const auto session = ActiveSession();
		const auto active = session && Ghost::Get(session).active();
		return Text(active
			? Phrase::TurnGhostModeOff
			: Phrase::TurnGhostModeOn);
	});
}

void TrayToggle() {
	if (const auto session = ActiveSession()) {
		Ghost::Toggle(session);
	}
}

} // namespace TGHub
