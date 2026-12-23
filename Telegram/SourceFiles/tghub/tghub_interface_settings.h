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

namespace TGHub::Interface {

// Settings > TGHub > "Appearance", without the app icon.
void SetupAppearance(
	not_null<Ui::VerticalLayout*> container,
	not_null<Window::SessionController*> controller);

// Settings > TGHub > "Behavior".
void SetupBehavior(
	not_null<Ui::VerticalLayout*> container,
	not_null<Window::SessionController*> controller);

} // namespace TGHub::Interface
