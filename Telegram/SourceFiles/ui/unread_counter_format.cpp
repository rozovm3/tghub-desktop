/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "ui/unread_counter_format.h"
#include "tghub/tghub_interface.h"

QString FormatUnreadCounter(
		int unreadCounter,
		bool hasMentionOrReaction,
		bool narrow) {
	if (unreadCounter <= 0) {
		return QString();
	}
	if (!narrow) {
		return TGHub::Interface::FormatWholeCount(unreadCounter);
	}
	if (hasMentionOrReaction && (unreadCounter > 999)) {
		return u"99+"_q;
	}
	if (unreadCounter > 999999) {
		return u"99999+"_q;
	}
	return QString::number(unreadCounter);
}

QString FormatUnreadCounterShort(int unreadCounter, bool icon) {
	if (!icon
		&& TGHub::Interface::Has(
			TGHub::Interface::Option::ExactNumbers)) {
		return TGHub::Interface::FormatWholeCount(unreadCounter);
	}
	return (unreadCounter < 1'000)
		? QString::number(unreadCounter)
		: (unreadCounter < 1'000'000)
		? (QString::number(unreadCounter / 1'000) + 'K')
		: (unreadCounter < 1'000'000'000)
		? (QString::number(unreadCounter / 1'000'000) + 'M')
		: (QString::number(unreadCounter / 1'000'000'000) + 'B');
}