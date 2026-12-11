/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Ui {
class VerticalLayout;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

// TGHub Ghost Mode quick switches: what the switch in Settings ▸ TGHub
// does, for the account of the window or the active account.
namespace TGHub {

// The main menu: a "Ghost Mode" switch, like "Night Mode".
void AddMainMenuToggle(
	not_null<Ui::VerticalLayout*> menu,
	not_null<Window::SessionController*> controller);

// The tray menu: "Turn Ghost Mode on / off" for the active account.
// The text is updated with `updates` and on any Ghost Mode change.
[[nodiscard]] rpl::producer<QString> TrayToggleText(
	rpl::producer<> updates);
void TrayToggle();

} // namespace TGHub
