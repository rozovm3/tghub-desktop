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
#include "tghub/tghub_sync_screen.h"
#include "ui/layers/show.h"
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

void ToggleGhost(
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session) {
	const auto enabled = !Ghost::Get(session).active();
	Sync::TurnGhost(show, session, [=](Ghost::Settings settings) {
		return settings.withGhostMode(enabled);
	});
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
	// The switch shows only what the settings say: with every option
	// locked a click changes nothing, so the switch doesn't move either.
	button->toggleOn(Ghost::Value(
		session
	) | rpl::map([](const Ghost::Settings &settings) {
		return settings.active();
	}), true);
	button->addClickHandler([=] {
		ToggleGhost(controller->uiShow(), session);
	});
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
		ToggleGhost(nullptr, session);
	}
}

} // namespace TGHub
