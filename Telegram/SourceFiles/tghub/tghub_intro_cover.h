/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

// The header of the first screen, in the colors of TGHub in every theme.
namespace TGHub::IntroCover {

[[nodiscard]] QColor Background();
[[nodiscard]] QColor Decoration();

// In the middle of "place", as high as it.
void PaintPlane(QPainter &p, const QRect &place);

} // namespace TGHub::IntroCover
