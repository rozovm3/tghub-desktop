/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

// TGHub app icon: "Default" or "Speed lines", chosen in Settings > TGHub
// for the whole app, stored in the app settings (Core::Settings prefs).
// The window, taskbar and tray pictures follow the choice at once: they all
// come from Window::Logo / LogoNoMargin. The icon of TGHub.exe and its
// shortcuts is built into the exe and stays the default one.
namespace TGHub {

enum class AppIcon {
	Default = 0,
	Streaks = 1,
};

inline constexpr auto kAppIcons = std::array{
	AppIcon::Default,
	AppIcon::Streaks,
};

[[nodiscard]] AppIcon CurrentAppIcon();
[[nodiscard]] rpl::producer<AppIcon> AppIconValue();
void SetAppIcon(AppIcon icon);

// The 256 px picture of an icon, with the transparent margin of the
// official logo_256.png or without it.
[[nodiscard]] const QImage &AppIconImage(AppIcon icon, bool noMargin);

// Window::Logo / LogoNoMargin: the picture of the chosen icon.
[[nodiscard]] const QImage &AppIconLogo(bool noMargin);

} // namespace TGHub
