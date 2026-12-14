/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_lang.h"

#include "lang/lang_instance.h"
#include "ui/text/text_utilities.h"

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
	case Phrase::SendOfflineAfterOnline:
		return pick(
			"Автоматический «офлайн»",
			"Go offline automatically");
	case Phrase::LockHint:
		return pick(
			"Нажмите на опцию правой кнопкой, чтобы зафиксировать её "
			"значение: переключатель «Режим призрака» её не меняет. "
			"«Автоматический «офлайн»» отправляет «не в сети» сразу после "
			"ваших сообщений и реакций и работает вместе с «Не отправлять "
			"«онлайн»».",
			"Right-click an option to lock its value: the Ghost Mode switch "
			"leaves it alone. \"Go offline automatically\" sends "
			"\"offline\" right after your messages and reactions and works "
			"together with \"Don't send online status\".");
	case Phrase::ReadAfterAction:
		return pick("Читать при действиях", "Read on interaction");
	case Phrase::ReadAfterActionAbout:
		return pick(
			"Чат читается, когда вы отправляете в него сообщение или "
			"реакцию. Действует, пока включено «Не читать сообщения».",
			"A chat is marked read when you send a message or a reaction "
			"to it. Works while \"Don't read messages\" is on.");
	case Phrase::UseScheduledMessages:
		return pick("Использовать отложку", "Use scheduled messages");
	case Phrase::UseScheduledMessagesAbout:
		return pick(
			"Пока режим призрака включён, сообщения уходят отложенными на "
			"12 секунд, с файлами дольше: сама отправка не показывает вас "
			"«в сети». Не действует в Избранном и в чатах с ботами.",
			"While Ghost Mode is on, messages go out scheduled 12 seconds "
			"ahead, longer with files, so sending them does not show you "
			"online. Not in Saved Messages or chats with bots.");
	case Phrase::SendWithoutSound:
		return pick("Отправлять без звука", "Send without sound");
	case Phrase::SendWithoutSoundNever:
		return pick("Никогда", "Never");
	case Phrase::SendWithoutSoundInGhostMode:
		return pick("В режиме призрака", "In Ghost Mode");
	case Phrase::SendWithoutSoundAlways:
		return pick("Всегда", "Always");
	case Phrase::SuggestForStories:
		return pick(
			"Предлагать призрака для историй",
			"Suggest Ghost Mode for stories");
	case Phrase::SuggestForStoriesAbout:
		return pick(
			"Когда вы открываете истории, а «Не читать истории» выключено, "
			"спросить, отправлять ли просмотры.",
			"When you open stories while \"Don't read stories\" is off, "
			"ask whether to send the views.");
	case Phrase::TurnGhostModeOn:
		return pick("Включить режим призрака", "Turn Ghost Mode on");
	case Phrase::TurnGhostModeOff:
		return pick("Выключить режим призрака", "Turn Ghost Mode off");
	case Phrase::StoryPromptText:
		return pick(
			"Не отправлять просмотры историй? Авторы не увидят вас среди "
			"зрителей. Это включит «Не читать истории».",
			"Don't send story views? Authors won't see you among the "
			"viewers. This turns \"Don't read stories\" on.");
	case Phrase::StoryPromptHide:
		return pick("Не отправлять", "Don't send");
	case Phrase::StoryPromptView:
		return pick("Смотреть открыто", "View normally");
	case Phrase::AppIcon:
		return pick("Иконка приложения", "App icon");
	case Phrase::AppIconDefault:
		return pick("Основная", "Default");
	case Phrase::AppIconStreaks:
		return pick("Острые полосы", "Speed lines");
	case Phrase::AppIconAbout:
		return pick(
			"Меняется значок окна, панели задач и трея. Значок файла "
			"TGHub.exe и его ярлыков остаётся основным.",
			"Changes the icon of the window, the taskbar and the tray. "
			"TGHub.exe and its shortcuts keep the default icon.");
	case Phrase::IntroAbout: // API terms 2.2: said on the intro screen.
		return pick(
			"Неофициальный клиент Telegram\nна основе Telegram API.",
			"Unofficial Telegram client\nbuilt on the Telegram API.");
	case Phrase::HideReadLocally:
		return pick("Скрывать прочитанное у себя", "Hide read locally");
	case Phrase::HideReadLocallyAbout:
		return pick(
			"Пока включено «Не читать сообщения», показанные сообщения "
			"выглядят прочитанными только у вас: собеседник и сервер "
			"по-прежнему видят их непрочитанными.",
			"While \"Don't read messages\" is on, messages you have seen "
			"look read only to you: the sender and the server still see "
			"them unread.");
	case Phrase::AboutText: // {api} is the "Telegram API" link.
		return pick(
			"Неофициальный клиент Telegram на основе {api}.",
			"Unofficial Telegram client based on the {api}.");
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

rpl::producer<TextWithEntities> AboutText() {
	return Value(
		Phrase::AboutText
	) | rpl::map([](const QString &text) {
		const auto api = u"{api}"_q;
		const auto index = text.indexOf(api);
		auto result = TextWithEntities{ text.mid(0, index) };
		result.append(Ui::Text::Link(
			u"Telegram API"_q,
			u"https://core.telegram.org/api"_q));
		result.append(text.mid(index + api.size()));
		return result;
	});
}

} // namespace TGHub
