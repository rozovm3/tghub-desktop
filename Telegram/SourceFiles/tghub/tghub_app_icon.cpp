/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_app_icon.h"

#include "core/application.h"
#include "core/core_settings.h"
#include "mainwindow.h"
#include "tray.h"
#include "window/window_controller.h"

namespace TGHub {
namespace {

// An int in the app settings prefs, missing means AppIcon::Default.
constexpr auto kPrefKey = std::string_view("tghub_app_icon");

[[nodiscard]] rpl::event_stream<AppIcon> &Changes() {
	static auto result = rpl::event_stream<AppIcon>();
	return result;
}

[[nodiscard]] QString ImagePath(AppIcon icon, bool noMargin) {
	switch (icon) {
	case AppIcon::Default:
		return noMargin
			? u":/gui/art/logo_256_no_margin.png"_q
			: u":/gui/art/logo_256.png"_q;
	case AppIcon::Streaks:
		return noMargin
			? u":/gui/art/tghub_streaks_logo_256_no_margin.png"_q
			: u":/gui/art/tghub_streaks_logo_256.png"_q;
	}
	Unexpected("AppIcon in TGHub::ImagePath.");
}

void RefreshIcons() {
	auto &app = Core::App();
	app.refreshApplicationIcon();
	app.tray().updateIconCounters();
	app.enumerateWindows([](not_null<Window::Controller*> window) {
		const auto widget = static_cast<Window::MainWindow*>(
			window->widget().get());
		widget->updateWindowIcon();
	});
}

} // namespace

AppIcon CurrentAppIcon() {
	if (!Core::IsAppLaunched()) {
		return AppIcon::Default;
	}
	const auto value = Core::App().settings().readPref<int>(kPrefKey, 0);
	return (value == int(AppIcon::Streaks))
		? AppIcon::Streaks
		: AppIcon::Default;
}

rpl::producer<AppIcon> AppIconValue() {
	return rpl::single(CurrentAppIcon()) | rpl::then(Changes().events());
}

void SetAppIcon(AppIcon icon) {
	if (CurrentAppIcon() == icon) {
		return;
	}
	auto &settings = Core::App().settings();
	if (icon == AppIcon::Default) {
		settings.clearPref(kPrefKey);
	} else {
		settings.writePref<int>(kPrefKey, int(icon));
	}
	Changes().fire_copy(icon);
	RefreshIcons();
}

const QImage &AppIconImage(AppIcon icon, bool noMargin) {
	static auto images = std::array<QImage, 2 * kAppIcons.size()>();
	auto &result = images[int(icon) * 2 + (noMargin ? 1 : 0)];
	if (result.isNull()) {
		result = QImage(ImagePath(icon, noMargin));
	}
	return result;
}

const QImage &AppIconLogo(bool noMargin) {
	return AppIconImage(CurrentAppIcon(), noMargin);
}

} // namespace TGHub
