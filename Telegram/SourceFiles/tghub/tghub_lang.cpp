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
			"«в сети». Не действует в Избранном и для эфемерных сообщений "
			"ботам.",
			"While Ghost Mode is on, messages go out scheduled 12 seconds "
			"ahead, longer with files, so sending them does not show you "
			"online. Not in Saved Messages or for ephemeral bot messages.");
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
	case Phrase::AboutText: // {api} is the "Telegram API" link.
		return pick(
			"Неофициальный клиент Telegram на основе {api}.",
			"Unofficial Telegram client based on the {api}.");
	case Phrase::MessageSaving:
		return pick(
			"Сохранение сообщений",
			"Message saving");
	case Phrase::SaveDeleted:
		return pick(
			"Сохранять удалённые сообщения",
			"Save deleted messages");
	case Phrase::SaveEdits:
		return pick(
			"Сохранять историю изменений",
			"Save edit history");
	case Phrase::SaveMedia:
		return pick(
			"Сохранять медиа",
			"Save media");
	case Phrase::ChatsPrivate:
		return pick(
			"Личные чаты",
			"Private chats");
	case Phrase::ChatsGroups:
		return pick(
			"Группы",
			"Groups");
	case Phrase::ChatsChannels:
		return pick(
			"Каналы",
			"Channels");
	case Phrase::PrivateGroups:
		return pick(
			"Частные группы",
			"Private groups");
	case Phrase::PublicGroups:
		return pick(
			"Публичные группы",
			"Public groups");
	case Phrase::PrivateChannels:
		return pick(
			"Частные каналы",
			"Private channels");
	case Phrase::PublicChannels:
		return pick(
			"Публичные каналы",
			"Public channels");
	case Phrase::SavingAbout:
		return pick(
			"Удалённые сообщения остаются в чате с меткой, прежние версии изменённых — в меню сообщения. Медиа копируется, только если файл уже был скачан. Всё хранится зашифрованным в папке аккаунта на этом компьютере и удаляется при выходе из аккаунта.",
			"Deleted messages stay in the chat with a label, earlier versions of edited ones are in the message menu. Media is copied only if the file was already downloaded. Everything is kept encrypted in the account folder on this computer and is removed when you log out.");
	case Phrase::SaveFormatting:
		return pick(
			"Сохранять форматирование",
			"Save formatting");
	case Phrase::SaveReactions:
		return pick(
			"Сохранять реакции",
			"Save reactions");
	case Phrase::SaveInBots:
		return pick(
			"Сохранять в чатах с ботами",
			"Save in chats with bots");
	case Phrase::DeletedLabel:
		return pick(
			"Метка удалённых",
			"Deleted label");
	case Phrase::EditedLabel:
		return pick(
			"Метка изменённых",
			"Edited label");
	case Phrase::LabelNone:
		return pick(
			"Нет",
			"None");
	case Phrase::LabelCustom:
		return pick(
			"Свой текст",
			"Custom text");
	case Phrase::LabelDefault:
		return pick(
			"Как в Telegram",
			"As in Telegram");
	case Phrase::UseIcons:
		return pick(
			"Иконки вместо меток",
			"Icons instead of labels");
	case Phrase::Translucent:
		return pick(
			"Полупрозрачные удалённые",
			"Translucent deleted messages");
	case Phrase::KeepSaved:
		return pick(
			"Хранить сохранённое",
			"Keep saved messages");
	case Phrase::KeepForever:
		return pick(
			"Всегда",
			"Forever");
	case Phrase::KeepYear:
		return pick(
			"1 год",
			"1 year");
	case Phrase::KeepMonths:
		return pick(
			"3 месяца",
			"3 months");
	case Phrase::KeepMonth:
		return pick(
			"1 месяц",
			"1 month");
	case Phrase::KeepWeek:
		return pick(
			"1 неделя",
			"1 week");
	case Phrase::KeepAbout:
		return pick(
			"Срок считается с момента удаления или изменения сообщения. Старше срока сохранённое удаляется само.",
			"The period counts from when the message was deleted or edited. Anything older is removed by itself.");
	case Phrase::Deleted:
		return pick(
			"удалено",
			"deleted");
	case Phrase::Burned:
		return pick(
			"сгорело",
			"burned");
	case Phrase::EditHistory:
		return pick(
			"История изменений",
			"Edit history");
	case Phrase::KeepForMe:
		return pick(
			"Оставить у себя",
			"Keep for me");
	case Phrase::DeletedMessages:
		return pick(
			"Удалённые сообщения",
			"Deleted messages");
	case Phrase::ClearDeleted:
		return pick(
			"Очистить удалённые в этом чате",
			"Clear deleted in this chat");
	case Phrase::ClearDeletedSure:
		return pick(
			"Удалить все сохранённые удалённые сообщения этого чата? На сервер ничего не уйдёт.",
			"Remove all saved deleted messages of this chat? Nothing is sent to the server.");
	case Phrase::NoDeleted:
		return pick(
			"В этом чате нет сохранённых удалённых сообщений.",
			"No saved deleted messages in this chat.");
	case Phrase::VersionReceived:
		return pick(
			"Получено {date}",
			"Received {date}");
	case Phrase::CurrentVersion:
		return pick(
			"Текущая",
			"Current");
	case Phrase::MarkViewed:
		return pick(
			"Отметить просмотренным",
			"Mark as viewed");
	case Phrase::MediaRemoved:
		return pick(
			"медиа удалено из сохранённого",
			"media removed from saved");
	case Phrase::Search:
		return pick(
			"Поиск",
			"Search");
	case Phrase::StorageUsage:
		return pick(
			"Использование памяти",
			"Storage usage");
	case Phrase::UsageTotal:
		return pick(
			"Всего занято",
			"Total used");
	case Phrase::UsageAbout:
		return pick(
			"Сохранённые удалённые и изменённые сообщения этого аккаунта. Кэш Telegram сюда не входит.",
			"Saved deleted and edited messages of this account. Telegram's cache is not counted here.");
	case Phrase::UsagePhotos:
		return pick(
			"Фото",
			"Photos");
	case Phrase::UsageVideos:
		return pick(
			"Видео",
			"Videos");
	case Phrase::UsageFiles:
		return pick(
			"Файлы",
			"Files");
	case Phrase::UsageVoice:
		return pick(
			"Голосовые и кружки",
			"Voice and video messages");
	case Phrase::UsageMusic:
		return pick(
			"Музыка",
			"Music");
	case Phrase::UsageGifs:
		return pick(
			"GIF",
			"GIFs");
	case Phrase::UsageText:
		return pick(
			"Текст и версии",
			"Text and versions");
	case Phrase::ClearSelected:
		return pick(
			"Очистить выбранное",
			"Clear selected");
	case Phrase::ClearSelectedSure:
		return pick(
			"Удалить выбранное из сохранённого? Это нельзя отменить.",
			"Remove the selected from saved? This cannot be undone.");
	case Phrase::SelfDestructPhotoHint:
		return pick(
			"TGHub сохранил это фото: оно не исчезнет, смотрите и сохраняйте его когда угодно.",
			"TGHub kept this photo: it won't disappear, view and save it any time.");
	case Phrase::SelfDestructVideoHint:
		return pick(
			"TGHub сохранил это видео: оно не исчезнет, смотрите и сохраняйте его когда угодно.",
			"TGHub kept this video: it won't disappear, view and save it any time.");
	case Phrase::UsageEmpty:
		return pick(
			"Пока ничего не сохранено.",
			"Nothing is saved yet.");
	case Phrase::UsageByChat:
		return pick(
			"По чатам",
			"By chat");
	case Phrase::ExceptionSaving:
		return pick(
			"Сохранение",
			"Saving");
	case Phrase::ExceptionReading:
		return pick(
			"Чтение",
			"Reading");
	case Phrase::ExceptionTyping:
		return pick(
			"Печатает",
			"Typing");
	case Phrase::ExceptionDefault:
		return pick(
			"По умолчанию",
			"Default");
	case Phrase::ExceptionSavingNever:
		return pick(
			"Не сохранять",
			"Don't save");
	case Phrase::ExceptionSavingAlways:
		return pick(
			"Всегда сохранять",
			"Always save");
	case Phrase::ExceptionReadingNever:
		return pick(
			"Никогда не читать",
			"Never read");
	case Phrase::ExceptionReadingAlways:
		return pick(
			"Всегда читать",
			"Always read");
	case Phrase::ExceptionTypingNever:
		return pick(
			"Никогда не отправлять",
			"Never send");
	case Phrase::ExceptionTypingAlways:
		return pick(
			"Всегда отправлять",
			"Always send");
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
