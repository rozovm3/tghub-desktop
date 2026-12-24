/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "settings/settings_type.h"

namespace Main {
class Session;
} // namespace Main

namespace TGHub::Ghost {
struct Settings;
} // namespace TGHub::Ghost

namespace Ui {
class Show;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

// Settings > TGHub > Sync, and the boxes that begin there or with a link.
namespace TGHub::Sync {

[[nodiscard]] Settings::Type SettingsId();

// "On" or nothing, for the button that opens it.
[[nodiscard]] rpl::producer<QString> ShortStatus(
	not_null<Main::Session*> session);

// Shows the address in the link. Nothing is sent before the choice.
void ShowLinkBox(
	not_null<Window::SessionController*> controller,
	const QString &url);

// Ghost Mode turned on goes to the other devices, turned off asks where, if
// there are any. "Option" is the name of a single option, empty for the
// switch. Without "show" there is nobody to ask: only on this device.
void TurnGhost(
	std::shared_ptr<Ui::Show> show,
	not_null<Main::Session*> session,
	Fn<Ghost::Settings(Ghost::Settings)> change,
	const QString &option = QString(),
	Fn<void()> cancelled = nullptr);

} // namespace TGHub::Sync
