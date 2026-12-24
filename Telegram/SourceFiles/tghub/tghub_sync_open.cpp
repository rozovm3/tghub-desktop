/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_open.h"

#include "core/application.h"
#include "core/click_handler_types.h"
#include "data/data_session.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "tghub/tghub_message_history_state.h"
#include "tghub/tghub_sync_lang.h"
#include "tghub/tghub_sync_link.h"
#include "tghub/tghub_sync_screen.h"
#include "ui/text/text_entity.h"
#include "window/window_session_controller.h"

#include <QtCore/QRegularExpression>

namespace TGHub::Sync {
namespace {

const auto kScheme = u"tghub-sync://"_q;

[[nodiscard]] bool MayHoldLink(const EntityInText &entity) {
	return (entity.type() == EntityType::Spoiler)
		|| (entity.type() == EntityType::Blockquote);
}

} // namespace

TextWithEntities WithLinks(TextWithEntities text) {
	if (!text.text.contains(kScheme, Qt::CaseInsensitive)) {
		return text;
	}
	static const auto expression = QRegularExpression(
		u"(?<![\\w])tghub-sync://(join|server)\\?"
		"[A-Za-z0-9_\\-\\.:=&%]*[A-Za-z0-9_\\-]"_q,
		QRegularExpression::CaseInsensitiveOption);
	auto &entities = text.entities;
	auto matches = expression.globalMatch(text.text);
	while (matches.hasNext()) {
		const auto match = matches.next();
		const auto from = int(match.capturedStart());
		const auto till = int(match.capturedEnd());
		if (!ParseLink(match.captured())) {
			continue;
		}
		// Telegram may take a part of it for a link, a mention or a mail.
		entities.erase(ranges::remove_if(entities, [&](
				const EntityInText &entity) {
			return (entity.offset() < till)
				&& (entity.offset() + entity.length() > from)
				&& !MayHoldLink(entity);
		}), entities.end());
		auto i = ranges::lower_bound(
			entities,
			from,
			std::less<>(),
			&EntityInText::offset);
		while (i != entities.end() && i->offset() == from) {
			++i;
		}
		entities.insert(i, EntityInText(
			EntityType::CustomUrl,
			from,
			till - from,
			match.captured()));
	}
	return text;
}

bool HandleLink(const QString &url, const QVariant &context) {
	if (!url.startsWith(kScheme, Qt::CaseInsensitive)) {
		return false;
	}
	const auto my = context.value<ClickHandlerContext>();
	const auto controller = my.sessionWindow.get();
	const auto item = (controller && my.itemId)
		? controller->session().data().message(my.itemId)
		: nullptr;
	if (!controller || (item && item->isSponsored())) {
		return false; // An advertisement is left to Telegram's own code.
	} else if (!Core::App().passcodeLocked()) {
		ShowLinkBox(controller, url);
	}
	return true;
}

QString DownloadLink(PeerId peer, ::MsgId id, TimeId version) {
	return u"internal:tghub_sync_media/%1/%2/%3"_q
		.arg(SerializePeerId(peer))
		.arg(id.bare)
		.arg(version);
}

QString DownloadLinkExpression() {
	return u"^tghub_sync_media/(\\d+)/(\\d+)/(\\d+)$"_q;
}

bool HandleDownload(
		Window::SessionController *controller,
		const QString &peer,
		const QString &id,
		const QString &version) {
	const auto state = controller
		? MessageHistory::Lookup(&controller->session())
		: nullptr;
	if (state && state->syncDownload(
			DeserializePeerId(peer.toULongLong()),
			::MsgId(id.toLongLong()),
			TimeId(version.toInt()))) {
		controller->showToast(TGHub::Text(SyncPhrase::Downloading));
	}
	return true;
}

} // namespace TGHub::Sync
