/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "settings/settings_type.h"

namespace Settings::Builder {
class SectionBuilder;
} // namespace Settings::Builder

namespace TGHub {

// Settings > TGHub: all our settings in one place, as in AyuGram.
[[nodiscard]] Settings::Type SettingsId();
[[nodiscard]] Settings::Type MessageSavingId();

// The "TGHub" button in the main settings.
void AddSettingsButton(Settings::Builder::SectionBuilder &builder);

} // namespace TGHub
