/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_lang.h"

#include "lang/lang_instance.h"
#include "tghub/tghub_lang.h"

namespace TGHub {

QString Text(SyncPhrase phrase) {
	const auto ru = Russian();
	const auto pick = [&](const char *russian, const char *english) {
		return QString::fromUtf8(ru ? russian : english);
	};
	switch (phrase) {
	case SyncPhrase::Title:
		return pick(
			"Sync",
			"Sync");
	case SyncPhrase::About:
		return pick(
			"Сохранённые сообщения, медиа и настройки TGHub будут "
			"одинаковы на всех ваших устройствах. Всё шифруется на "
			"устройстве: сервер видит только размеры и время.",
			"Saved messages, media and TGHub settings will be the same "
			"on all your devices. Everything is encrypted on the "
			"device: the server sees only sizes and times.");
	case SyncPhrase::PasteLink:
		return pick(
			"Вставить ссылку",
			"Paste Link");
	case SyncPhrase::PasteAbout:
		return pick(
			"Нужна ссылка от владельца сервера Sync. Нажмите на неё в "
			"чате или вставьте здесь.",
			"You need a link from the owner of a Sync server. Tap it "
			"in a chat or paste it here.");
	case SyncPhrase::NoLink:
		return pick(
			"В буфере обмена нет ссылки на сервер Sync.",
			"There is no link to a Sync server on the clipboard.");
	case SyncPhrase::BadLink:
		return pick(
			"Эта ссылка на сервер Sync неверна. Попросите новую.",
			"This link to a Sync server is not valid. Ask for a new "
			"one.");
	case SyncPhrase::ConnectSure:
		return pick(
			"Подключиться к серверу Sync?",
			"Connect to this Sync server?");
	case SyncPhrase::FirstDevice:
		return pick(
			"Это моё первое устройство",
			"This is my first device");
	case SyncPhrase::OtherDevice:
		return pick(
			"У меня уже есть Sync на другом устройстве",
			"I already use Sync on another device");
	case SyncPhrase::AlreadyConnected:
		return pick(
			"Sync уже подключён. Чтобы сменить сервер, сначала "
			"отключите это устройство.",
			"Sync is already connected. To use another server, "
			"disconnect this device first.");
	case SyncPhrase::NeedInvite:
		return pick(
			"В этой ссылке нет приглашения. С ней можно только "
			"подключиться к Sync, который уже есть на другом вашем "
			"устройстве.",
			"This link has no invitation. It can only be used to "
			"connect to Sync that you already have on another device.");
	case SyncPhrase::Status:
		return pick(
			"Состояние",
			"Status");
	case SyncPhrase::StatusSynced:
		return pick(
			"Синхронизировано",
			"Up to date");
	case SyncPhrase::StatusSyncing:
		return pick(
			"Синхронизация…",
			"Syncing…");
	case SyncPhrase::StatusOffline:
		return pick(
			"Нет связи с сервером",
			"Server unreachable");
	case SyncPhrase::StatusStopped:
		return pick(
			"Остановлено",
			"Stopped");
	case SyncPhrase::StatusConnecting:
		return pick(
			"Подключение…",
			"Connecting…");
	case SyncPhrase::StatusFailed:
		return pick(
			"Не удаётся сохранить данные Sync на диск",
			"Cannot save the data of Sync to the disk");
	case SyncPhrase::ProxyRefused:
		return pick(
			"Sync не работает через MTProto-прокси. Выключите прокси "
			"или используйте SOCKS5.",
			"Sync does not work through an MTProto proxy. Turn it off "
			"or use SOCKS5.");
	case SyncPhrase::ConnectDevice:
		return pick(
			"Подключить устройство",
			"Connect a Device");
	case SyncPhrase::Devices:
		return pick(
			"Устройства",
			"Devices");
	case SyncPhrase::Uploads:
		return pick(
			"Отправлять медиа",
			"Upload Media");
	case SyncPhrase::Downloads:
		return pick(
			"Загружать фото и голосовые сами",
			"Download Photos and Voice Messages Automatically");
	case SyncPhrase::Used:
		return pick(
			"Занято на сервере",
			"Used on the Server");
	case SyncPhrase::Server:
		return pick(
			"Сервер",
			"Server");
	case SyncPhrase::Disconnect:
		return pick(
			"Отключить Sync на этом устройстве",
			"Disconnect This Device");
	case SyncPhrase::DisconnectSure:
		return pick(
			"Отключить Sync на этом устройстве? Всё сохранённое "
			"останется здесь.",
			"Disconnect this device from Sync? Everything saved stays "
			"here.");
	case SyncPhrase::DisconnectErased:
		return pick(
			"Записей, стёртых на других устройствах за последние 7 дней: "
			"{count}. Они удалятся.",
			"Records erased on your other devices in the last 7 days: "
			"{count}. They will be deleted.");
	case SyncPhrase::DisconnectRestore:
		return pick(
			"Вернуть их и отключить",
			"Restore Them and Disconnect");
	case SyncPhrase::CleanupPaused:
		return pick(
			"Очистка по срокам остановлена. Проверьте сроки хранения.",
			"Clean-up by age is paused. Check how long messages are kept.");
	case SyncPhrase::KeepTerms:
		return pick(
			"Оставить эти сроки",
			"Keep These Terms");
	case SyncPhrase::ChangeTerms:
		return pick(
			"Изменить",
			"Change");
	case SyncPhrase::DisconnectNow:
		return pick(
			"Отключить сразу",
			"Disconnect Now");
	case SyncPhrase::DisconnectNowAbout:
		return pick(
			"Устройство отключается, как только отправит то, что ещё "
			"не отправлено. Если отключить сразу, другие устройства "
			"этого не получат, а в их списке оно останется, пока вы "
			"его там не отключите.",
			"This device disconnects once it has sent what still "
			"waits. If you disconnect now, the other devices will not "
			"get that, and will list this device until you disconnect "
			"it there.");
	case SyncPhrase::Leaving:
		return pick(
			"Отключение…",
			"Disconnecting…");
	case SyncPhrase::Cancel:
		return pick(
			"Отменить подключение",
			"Cancel Connecting");
	case SyncPhrase::CreateAbout:
		return pick(
			"Подключаемся к серверу. Это продолжится, даже если "
			"закрыть этот экран.",
			"Connecting to the server. This goes on even if you close "
			"this screen.");
	case SyncPhrase::CodeAbout:
		return pick(
			"Введите этот код в TGHub на новом устройстве: Настройки → "
			"TGHub → Sync",
			"Enter this code in TGHub on the new device: Settings → "
			"TGHub → Sync");
	case SyncPhrase::CodeUntil:
		return pick(
			"Код действует до {time}",
			"The code is valid until {time}");
	case SyncPhrase::CodeWait:
		return pick(
			"Получаем код…",
			"Getting a code…");
	case SyncPhrase::AllowSure:
		return pick(
			"Подключить это устройство к вашей истории?",
			"Connect this device to your history?");
	case SyncPhrase::AllowAbout:
		return pick(
			"Оно сможет читать всё, что сохранено в Sync. Сверьте "
			"название и время входа.",
			"It will be able to read everything saved in Sync. Check "
			"its name and login time.");
	case SyncPhrase::Allow:
		return pick(
			"Подключить",
			"Connect");
	case SyncPhrase::Decline:
		return pick(
			"Отклонить",
			"Decline");
	case SyncPhrase::Paired:
		return pick(
			"Устройство подключено",
			"The device is connected");
	case SyncPhrase::EnterCode:
		return pick(
			"Введите код с подключённого устройства",
			"Enter the code from a connected device");
	case SyncPhrase::CodeWaitOther:
		return pick(
			"Подтвердите подключение на другом устройстве.",
			"Confirm the connection on the other device.");
	case SyncPhrase::WrongCode:
		return pick(
			"Неверный код. Попросите новый код на подключённом "
			"устройстве.",
			"Wrong code. Get a new one on the connected device.");
	case SyncPhrase::WrongCodeHere:
		return pick(
			"Введён неверный код. Покажите новый.",
			"A wrong code was entered. Show a new one.");
	case SyncPhrase::CodeTimeout:
		return pick(
			"Время действия кода вышло. Нужен новый код.",
			"The code has expired. A new one is needed.");
	case SyncPhrase::CodeRefused:
		return pick(
			"Подключение отклонено.",
			"The connection was declined.");
	case SyncPhrase::Suspicious:
		return pick(
			"Код не подошёл три раза. Если вы не ошибались, кто-то "
			"может вмешиваться в связь с сервером.",
			"The code failed three times. If you made no mistake, "
			"somebody may be interfering with the connection.");
	case SyncPhrase::TooManyDevices:
		return pick(
			"Подключено слишком много устройств. Отключите ненужные.",
			"Too many devices are connected. Disconnect those you do "
			"not need.");
	case SyncPhrase::NewCode:
		return pick(
			"Новый код",
			"New Code");
	case SyncPhrase::ShowAnyway:
		return pick(
			"Всё равно показать код",
			"Show a Code Anyway");
	case SyncPhrase::ThisDevice:
		return pick(
			"Это устройство",
			"This device");
	case SyncPhrase::DeviceJoined:
		return pick(
			"Подключено {time}",
			"Connected {time}");
	case SyncPhrase::DeviceLogin:
		return pick(
			"Вход {time}",
			"Logged in {time}");
	case SyncPhrase::Remove:
		return pick(
			"Отключить от Sync",
			"Disconnect from Sync");
	case SyncPhrase::RemoveAbout:
		return pick(
			"Устройство перестанет получать новое. То, что оно уже "
			"получило, останется на нём.",
			"It will stop receiving anything new. What it already has "
			"stays on it.");
	case SyncPhrase::Stolen:
		return pick(
			"Устройство украдено или потеряно",
			"The device was stolen or lost");
	case SyncPhrase::StolenWhen:
		return pick(
			"Когда оно было у вас в последний раз?",
			"When did you last have it?");
	case SyncPhrase::StolenAbout:
		return pick(
			"Всё, что оно записало после этого, будет отменено на всех "
			"устройствах.",
			"Everything it wrote after that will be undone on all "
			"devices.");
	case SyncPhrase::RemoveAnytime:
		return pick(
			"Отключить устройство можно в любое время. Отменить всё, "
			"что оно записало, получится только в течение 7 дней после "
			"кражи.",
			"You can disconnect the device at any time. Everything it "
			"wrote can be undone only within 7 days of the theft.");
	case SyncPhrase::DeviceRemoved:
		return pick(
			"Отключено",
			"Disconnected");
	case SyncPhrase::DeviceRemoving:
		return pick(
			"Отключается",
			"Disconnecting");
	case SyncPhrase::DeviceUndoing:
		return pick(
			"Записи отменяются",
			"Being undone");
	case SyncPhrase::EndSession:
		return pick(
			"Завершите и его сеанс Telegram: Настройки → Устройства.",
			"End its Telegram session too: Settings → Devices.");
	case SyncPhrase::TooYoung:
		return pick(
			"Это устройство подключено меньше суток и пока не может "
			"отключать другие.",
			"This device was connected less than a day ago and cannot "
			"disconnect others yet.");
	case SyncPhrase::TooYoungInvite:
		return pick(
			"Это устройство подключено меньше суток и пока не может "
			"подключать другие. Получите код на устройстве, с которого "
			"вы начали Sync, или подождите.",
			"This device was connected less than a day ago and cannot "
			"connect others yet. Get the code on the device you "
			"started Sync with, or wait.");
	case SyncPhrase::RemoveFailed:
		return pick(
			"Сейчас это не удалось. Попробуйте позже.",
			"That did not work now. Try again later.");
	case SyncPhrase::Removing:
		return pick(
			"Устройство отключается.",
			"The device is being disconnected.");
	case SyncPhrase::TryAgain:
		return pick(
			"Попробовать ещё раз",
			"Try Again");
	case SyncPhrase::TryAgainSure:
		return pick(
			"Продолжить синхронизацию? Сначала узнайте у владельца "
			"сервера, что случилось.",
			"Go on syncing? First ask the owner of the server what has "
			"happened.");
	case SyncPhrase::Dishonest:
		return pick(
			"Сервер показывает устройствам разное. Синхронизация "
			"остановлена, сохранённое на месте. Свяжитесь с владельцем "
			"сервера.",
			"The server shows devices different things. Sync has "
			"stopped; what is saved is safe. Contact the owner of the "
			"server.");
	case SyncPhrase::LogFork:
		return pick(
			"Записи устройства «{device}» пришли в двух разных видах: "
			"его данные скопировали, или сервер показывает разное. "
			"Синхронизация остановлена, сохранённое на месте. "
			"Отключите это устройство и подключите его заново. Если "
			"это не помогло, свяжитесь с владельцем сервера.",
			"The records of the device “{device}” have come in two "
			"different forms: its data was copied, or the server shows "
			"different things. Sync has stopped; what is saved is safe. "
			"Disconnect this device and connect it again. If that does "
			"not help, contact the owner of the server.");
	case SyncPhrase::RemovedHere:
		return pick(
			"Это устройство отключено от Sync. Всё сохранённое "
			"осталось здесь. Если отключали не вы, создайте Sync "
			"заново и завершите чужие сеансы Telegram.",
			"This device was disconnected from Sync. Everything saved "
			"is still here. If it was not you, set up Sync again and "
			"end the other Telegram sessions.");
	case SyncPhrase::CreateAgain:
		return pick(
			"Создать Sync заново",
			"Set Up Sync Again");
	case SyncPhrase::JoinAgain:
		return pick(
			"Подключиться по коду",
			"Connect with a Code");
	case SyncPhrase::LogLost:
		return pick(
			"На сервере больше нет того, что записало это устройство. "
			"Подключите его заново: всё сохранённое осталось здесь и "
			"будет отправлено ещё раз.",
			"The server no longer has what this device had written. "
			"Connect it again: everything saved is still here and will "
			"be sent once more.");
	case SyncPhrase::Damaged:
		return pick(
			"Данные Sync на этом устройстве повреждены. Подключите его "
			"заново. Всё сохранённое осталось здесь.",
			"The data of Sync on this device is damaged. Connect it "
			"again. Everything saved is still here.");
	case SyncPhrase::ConnectAgain:
		return pick(
			"Подключить заново",
			"Connect Again");
	case SyncPhrase::WarnServer:
		return pick(
			"Сервер не отвечает как сервер Sync из вашей ссылки. "
			"Проверьте ссылку и обновите TGHub.",
			"The server does not answer as the Sync server of your "
			"link. Check the link and update TGHub.");
	case SyncPhrase::WarnRestored:
		return pick(
			"Сервер Sync восстановлен из резервной копии. Проверьте "
			"список устройств и то, что вы удаляли в последнее время.",
			"The Sync server was restored from a backup. Check the "
			"devices and what you have deleted lately.");
	case SyncPhrase::WarnNoRoom:
		return pick(
			"На сервере Sync закончилось место. Новое пока остаётся на "
			"этом устройстве.",
			"The Sync server is out of space. What is new stays on "
			"this device for now.");
	case SyncPhrase::WarnDenied:
		return pick(
			"Владелец сервера закрыл доступ к Sync.",
			"The owner of the server has closed the access to Sync.");
	case SyncPhrase::WarnInviteGone:
		return pick(
			"Это приглашение уже использовано или отозвано. Попросите "
			"у владельца сервера новую ссылку.",
			"This invitation has been used or taken back. Ask the "
			"owner of the server for a new link.");
	case SyncPhrase::WarnWithheld:
		return pick(
			"Сервер не отдаёт записи устройства «{device}».",
			"The server keeps back what the device “{device}” has "
			"written.");
	case SyncPhrase::WarnSilent:
		return pick(
			"От устройства «{device}» больше двух недель ничего нет.",
			"Nothing has come from the device “{device}” for more than "
			"two weeks.");
	case SyncPhrase::WarnNotUnderstood:
		return pick(
			"Устройство «{device}» пишет то, чего эта версия не "
			"понимает. Обновите TGHub здесь.",
			"The device “{device}” writes what this version does not "
			"understand. Update TGHub here.");
	case SyncPhrase::WarnNotRemoved:
		return pick(
			"Устройство «{device}» всё ещё подключено. Попробуйте "
			"отключить его ещё раз.",
			"The device “{device}” is still connected. Try to "
			"disconnect it again.");
	case SyncPhrase::WarnNoSnapshot:
		return pick(
			"Старые сообщения пока не удаётся получить с сервера.",
			"Older messages cannot be read from the server for now.");
	case SyncPhrase::WarnClock:
		return pick(
			"На этом или на другом устройстве неверное время. Если на "
			"этом, синхронизация не идёт, пока время не исправлено.",
			"The time is wrong on this or on another device. If it is "
			"this one, nothing is synced until the time is right.");
	case SyncPhrase::WarnUnreadable:
		return pick(
			"Часть записей устройства «{device}» здесь не читается.",
			"Some of what the device “{device}” has written cannot be "
			"read here.");
	case SyncPhrase::WarnStillCounts:
		return pick(
			"Устройство «{device}» отключено, но то, что оно записало, "
			"осталось: прошло слишком много времени, или здесь неизвестно, "
			"что было раньше. Проверьте настройки и последние удаления "
			"сами. Можно назвать то же время и на другом вашем устройстве.",
			"The device “{device}” is disconnected, but what it has "
			"written stays: too much time has passed, or it is not known "
			"here what was there before. Check the settings and the last "
			"erasures yourself. You can also name the same time on "
			"another device of yours.");
	case SyncPhrase::WarnContradicts:
		return pick(
			"Устройства «{device}» и «{other}» сообщают разное. Если "
			"не знаете почему, начните с проверки второго.",
			"The devices “{device}” and “{other}” contradict each "
			"other. If you do not know why, look at the second one "
			"first.");
	case SyncPhrase::WarnLeftOut:
		return pick(
			"Это устройство не может читать новые записи: ему не "
			"передали доступ ({devices}). Если вы об этом ничего не "
			"знаете, отключите то устройство.",
			"This device cannot read new records: it was not given "
			"access to them ({devices}). If you know nothing of this, "
			"disconnect that device.");
	case SyncPhrase::WarnUnsent:
		return pick(
			"Не отправлено на сервер: {count}. Это осталось только "
			"здесь.",
			"Not sent to the server: {count}. It is only here.");
	case SyncPhrase::WarnAlsoRemoved:
		return pick(
			"Отключены и устройства, которые подключило украденное: "
			"{devices}. Если среди них есть ваше, подключите его "
			"заново.",
			"The devices that the stolen one had connected are "
			"disconnected too: {devices}. If one of them is yours, "
			"connect it again.");
	case SyncPhrase::WarnNothingSince:
		return pick(
			"Устройство «{device}» отключено. Насколько известно, после "
			"указанного времени оно ничего не записало, поэтому "
			"отменять было нечего. Если что-то не так, повторите с "
			"более ранним временем.",
			"The device “{device}” is disconnected. As far as is known, "
			"it had written nothing after that time, so there was "
			"nothing to undo. If something is wrong, repeat it with an "
			"earlier time.");
	case SyncPhrase::WarnRecoverySet:
		return pick(
			"Для Sync задан резервный ключ, устройство: {device}. С ним "
			"можно читать новые записи и отключать устройства. Если это "
			"были не вы, отключите это устройство как украденное.",
			"A recovery key was set for Sync, device: {device}. With it "
			"one can read new records and disconnect devices. If it was "
			"not you, disconnect this device as stolen.");
	case SyncPhrase::WarnRecoveryDropped:
		return pick(
			"Резервный ключ Sync больше не действует.",
			"The recovery key of Sync is not valid any more.");
	case SyncPhrase::WarnRecoveryVoid:
		return pick(
			"Резервный ключ Sync больше не действует: его задали с "
			"отключённого устройства.",
			"The recovery key of Sync is not valid any more: it was set "
			"on a device that is disconnected.");
	case SyncPhrase::ReplaceInviteSure:
		return pick(
			"Использовать это приглашение вместо прежнего? Всё "
			"сохранённое останется.",
			"Use this invitation instead of the last one? Everything "
			"saved stays.");
	case SyncPhrase::ReplaceInvite:
		return pick(
			"Использовать",
			"Use");
	case SyncPhrase::HiddenShow:
		return pick(
			"Показать скрытые записи",
			"Show Hidden Records");
	case SyncPhrase::HiddenMedia:
		return pick(
			"Медиа",
			"Media");
	case SyncPhrase::HiddenMore:
		return pick(
			"И ещё: {count}",
			"And more: {count}");
	case SyncPhrase::Terms:
		return pick(
			"Сроки хранения",
			"Storage Terms");
	case SyncPhrase::TermsAbout:
		return pick(
			"После отключения украденного устройства сроки могли стать "
			"длиннее, чем вам нужно. Проверьте их.",
			"After a stolen device was disconnected the terms may be "
			"longer than you want. Check them.");
	case SyncPhrase::TermsServer:
		return pick(
			"На сервере: сообщения — {copies}, медиа — {media}.",
			"On the server: messages — {copies}, media — {media}.");
	case SyncPhrase::TermsWeek:
		return pick(
			"Изменение срока на сервере действует через неделю.",
			"A change of a term on the server takes effect after a "
			"week.");
	case SyncPhrase::TermsServerForever:
		return pick(
			"Хранить на сервере всегда",
			"Keep on the Server Forever");
	case SyncPhrase::TermsHere:
		return pick(
			"На устройствах: личные чаты — {private}, группы — {groups}, "
			"каналы — {channels}. Изменить: Настройки → TGHub → "
			"Сохранение сообщений.",
			"On the devices: private chats — {private}, groups — "
			"{groups}, channels — {channels}. To change: Settings → "
			"TGHub → Message saving.");
	case SyncPhrase::TermForever:
		return pick(
			"всегда",
			"forever");
	case SyncPhrase::TermDays:
		return pick(
			"{count} дн.",
			"{count} days");
	case SyncPhrase::TakeBack:
		return pick(
			"Вернуть",
			"Bring back");
	case SyncPhrase::HiddenCount:
		return pick(
			"Скрыто записей: {count}. Посмотрите их перед удалением: "
			"среди них могут быть и ваши",
			"Hidden records: {count}. Look at them before deleting: "
			"some may be your own");
	case SyncPhrase::HiddenCountBy:
		return pick(
			"Скрыто записей: {count} — после отключения: {names}. "
			"Посмотрите их перед удалением: среди них могут быть и "
			"ваши",
			"Hidden records: {count}, after disconnecting: {names}. "
			"Look at them before deleting: some may be your own");
	case SyncPhrase::DropHidden:
		return pick(
			"Удалить",
			"Delete");
	case SyncPhrase::DropHiddenSure:
		return pick(
			"Удалить скрытые записи с этого устройства? Вернуть их "
			"после этого не получится.",
			"Delete the hidden records from this device? They cannot be "
			"brought back after that.");
	case SyncPhrase::GhostOffSure:
		return pick(
			"Выключить режим призрака?",
			"Turn off Ghost Mode?");
	case SyncPhrase::GhostOptionOffSure:
		return pick(
			"Выключить «{item}»?",
			"Turn off “{item}”?");
	case SyncPhrase::GhostOffHere:
		return pick(
			"Только на этом устройстве",
			"Only on This Device");
	case SyncPhrase::GhostOffEverywhere:
		return pick(
			"На всех устройствах",
			"On All Devices");
	case SyncPhrase::GhostTurnedOff:
		return pick(
			"Режим призрака выключен с другого устройства",
			"Ghost Mode was turned off from another device");
	case SyncPhrase::GhostKeepHere:
		return pick(
			"Оставить здесь",
			"Keep On Here");
	case SyncPhrase::WarnRemoved:
		return pick(
			"Устройство «{device}» отключено от Sync. Отключило: "
			"{other}.",
			"The device “{device}” was disconnected from Sync by "
			"{other}.");
	case SyncPhrase::WarnDistrusted:
		return pick(
			"Устройство «{device}» признано украденным. То, что оно "
			"записало после указанного времени, отменено на всех "
			"устройствах. Решение принято на устройстве: {other}.",
			"The device “{device}” was marked as stolen. What it wrote "
			"after the given time is taken back on all devices. This was "
			"done on: {other}.");
	case SyncPhrase::WarnRemovedEnded:
		return pick(
			"Устройство «{device}» отключено от Sync, потому что его "
			"сеанс Telegram будто бы завершён. Отключило: {other}. "
			"Проверьте в «Настройки → Устройства», что сеанса там "
			"правда нет.",
			"The device “{device}” was disconnected from Sync by "
			"{other}, which says that its Telegram session has ended. "
			"Check in Settings → Devices that it is really gone.");
	case SyncPhrase::UnknownDevice:
		return pick(
			"неизвестное",
			"an unknown device");
	case SyncPhrase::GhostChanged:
		return pick(
			"Режим призрака изменён на другом устройстве",
			"Ghost Mode was changed on another device");
	case SyncPhrase::MediaOnServer:
		return pick(
			"На сервере Sync. Нажмите, чтобы загрузить",
			"On the Sync server. Click to download");
	case SyncPhrase::MediaElsewhere:
		return pick(
			"Медиа осталось на другом устройстве",
			"The media is on another device");
	case SyncPhrase::Downloading:
		return pick(
			"Загружается с сервера Sync",
			"Downloading from the Sync server");
	case SyncPhrase::EraseEverywhere:
		return pick(
			"На всех устройствах",
			"On all devices");
	case SyncPhrase::EraseHere:
		return pick(
			"Только на этом",
			"Only on this one");
	case SyncPhrase::EraseWhereAbout:
		return pick(
			"На других устройствах это исчезнет, как только они выйдут "
			"на связь, и примерно через неделю будет удалено с них "
			"совсем.",
			"On the other devices it disappears as soon as they are "
			"online, and is deleted from them for good about a week "
			"later.");
	case SyncPhrase::EraseVersionSure:
		return pick(
			"Удалить эту версию из истории изменений?",
			"Delete this version from the edit history?");
	}
	Unexpected("Phrase in TGHub::Text.");
}

rpl::producer<QString> Value(SyncPhrase phrase) {
	return rpl::single(
		Lang::GetInstance().id()
	) | rpl::then(
		Lang::GetInstance().idChanges()
	) | rpl::map([=] {
		return Text(phrase);
	});
}

} // namespace TGHub
