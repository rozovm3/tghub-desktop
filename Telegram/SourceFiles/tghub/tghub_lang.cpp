/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_lang.h"

#include "lang/lang_instance.h"

namespace TGHub {
namespace {

[[nodiscard]] bool Russian() {
	const auto &instance = Lang::GetInstance();
	const auto ru = [](const QString &id) {
		return id.startsWith(u"ru"_q, Qt::CaseInsensitive);
	};
	return ru(instance.id()) || ru(instance.baseId());
}

} // namespace

QString Text(Phrase phrase) {
	const auto ru = Russian();
	const auto pick = [&](const char *russian, const char *english) {
		return QString::fromUtf8(ru ? russian : english);
	};
	switch (phrase) {
	case Phrase::GhostMode:
		return pick("Режим призрака", "Ghost Mode");
	case Phrase::DontReadMessages:
		return pick("Не читать сообщения", "Don't read messages");
	case Phrase::DontReadStories:
		return pick("Не читать истории", "Don't read stories");
	case Phrase::DontSendOnline:
		return pick(
			"Не отправлять «онлайн»",
			"Don't send online status");
	case Phrase::DontSendTyping:
		return pick(
			"Не отправлять «печатает»",
			"Don't send typing status");
	case Phrase::GhostModeAbout:
		return pick(
			"Настройки этого аккаунта. Чтобы прочитать сообщения вручную, "
			"нажмите на сообщение правой кнопкой и выберите «Прочитать»: "
			"будут прочитаны оно и всё, что выше.",
			"Settings of this account. To mark messages as read, "
			"right-click a message and choose Read: it and everything "
			"above it is marked read.");
	case Phrase::ReadUntil:
		return pick("Прочитать", "Read");
	}
	Unexpected("Phrase in TGHub::Text.");
}

rpl::producer<QString> Value(Phrase phrase) {
	return rpl::single(
		Lang::GetInstance().id()
	) | rpl::then(
		Lang::GetInstance().idChanges()
	) | rpl::map([=] {
		return Text(phrase);
	});
}

} // namespace TGHub
