/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_intro_cover.h"

#include "ui/painter.h"

namespace TGHub::IntroCover {
namespace {

// From docs/brand/tghub-plane-streaks.svg of the TGHub repository.
constexpr auto kLeft = 159.;
constexpr auto kTop = 188.3;
constexpr auto kWidth = 706.;
constexpr auto kHeight = 647.4;
constexpr auto kStroke = 18.;

} // namespace

QColor Background() {
	return QColor(0x0b, 0x0b, 0x0b);
}

QColor Decoration() {
	return QColor(0x2e, 0x1e, 0x0b);
}

void PaintPlane(QPainter &p, const QRect &place) {
	const auto light = QColor(0xff, 0xb0, 0x40);
	const auto dark = QColor(0xc9, 0x6f, 0x00);
	const auto main = QColor(0xff, 0x90, 0x00);
	const auto scale = place.height() / kHeight;

	auto hq = PainterHighQualityEnabler(p);
	p.save();
	p.translate(
		place.x() + (place.width() - kWidth * scale) / 2.,
		place.y());
	p.scale(scale, scale);
	p.translate(-kLeft, -kTop);
	p.setPen(QPen(
		Background(),
		kStroke,
		Qt::SolidLine,
		Qt::FlatCap,
		Qt::RoundJoin));
	const auto part = [&](const QColor &color, QPolygonF points) {
		p.setBrush(color);
		p.drawPolygon(points);
	};
	part(dark, { { { 365.7, 396.7 }, { 407.2, 446.1 }, { 159.0, 612.3 } } });
	part(main, { { { 433.8, 508.0 }, { 475.3, 557.4 }, { 162.9, 777.5 } } });
	part(dark, { { { 531.7, 594.5 }, { 573.2, 643.9 }, { 374.3, 768.6 } } });
	part(light, { { { 865.0, 188.3 }, { 175.5, 370.8 }, { 499.7, 435.9 } } });
	part(dark, { {
		{ 865.0, 188.3 },
		{ 499.7, 435.9 },
		{ 464.5, 524.4 },
		{ 557.8, 505.1 },
	} });
	part(main, { { { 865.0, 188.3 }, { 557.8, 505.1 }, { 565.6, 835.7 } } });
	p.restore();
}

} // namespace TGHub::IntroCover
