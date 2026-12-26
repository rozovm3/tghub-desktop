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

// From docs/brand/tghub-plane.svg of the TGHub repository.
constexpr auto kLeft = 159.;
constexpr auto kTop = 180.6;
constexpr auto kWidth = 706.;
constexpr auto kHeight = 662.8;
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
	part(light, { { { 865.0, 180.6 }, { 159.0, 367.4 }, { 491.0, 434.0 } } });
	part(dark, { {
		{ 865.0, 180.6 },
		{ 491.0, 434.0 },
		{ 454.8, 524.8 },
		{ 550.4, 505.0 },
	} });
	part(main, { { { 865.0, 180.6 }, { 550.4, 505.0 }, { 558.3, 843.4 } } });
	p.restore();
}

} // namespace TGHub::IntroCover
