/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_message_menu.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/unixtime.h"
#include "chat_helpers/compose/compose_show.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_chat_participant_status.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_download_manager.h"
#include "data/data_forum_topic.h"
#include "data/data_groups.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/history_item_helpers.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "storage/storage_account.h"
#include "tghub/tghub_interface.h"
#include "tghub/tghub_interface_data.h"
#include "tghub/tghub_lang.h"
#include "tghub/tghub_message_history.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/text/text_utilities.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_peer_menu.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>

namespace TGHub::MessageMenu {
namespace {

using Interface::Has;
using Interface::Option;

// Without the kept copies of what was deleted.
[[nodiscard]] HistoryItemsList CollectItems(const Request &request) {
	auto result = HistoryItemsList();
	const auto add = [&](not_null<HistoryItem*> item) {
		if (item->isRegular()
			&& !item->isService()
			&& !item->isSponsored()
			&& !IsAnchoredEphemeral(item)
			&& !MessageHistory::IsCopy(item)) {
			result.push_back(item);
		}
	};
	const auto item = not_null(request.item);
	const auto group = request.asGroup
		? item->history()->owner().groups().find(item)
		: nullptr;
	if (group) {
		for (const auto &part : group->items) {
			add(part);
		}
	} else {
		add(item);
	}
	return result;
}

// Self-destructing media can't be sent on, kept on this device or not.
[[nodiscard]] bool CanSendOn(not_null<const HistoryItem*> item) {
	const auto media = item->media();
	return item->allowsForward() && !(media && media->ttlSeconds());
}

[[nodiscard]] not_null<Data::Thread*> ThreadOf(not_null<HistoryItem*> item) {
	if (const auto topic = item->topic()) {
		return topic;
	}
	return item->history();
}

void Repeat(
		not_null<Main::Session*> session,
		const MessageIdsList &ids,
		MsgId commentsRootId,
		std::shared_ptr<ChatHelpers::Show> show,
		std::shared_ptr<SendPaymentHelper> payment,
		int starsApproved = 0) {
	auto items = session->data().idsToItems(ids);
	if (items.empty() || !ranges::all_of(items, CanSendOn)) {
		return;
	}
	const auto item = items.front();
	const auto history = item->history();
	const auto thread = ThreadOf(item);
	const auto error = GetErrorForSending(thread, {
		.topicRootId = thread->topicRootId(),
		.forward = &items,
	});
	if (error) {
		Data::ShowSendErrorToast(show, history->peer, error);
		return;
	}
	auto action = Api::SendAction(thread);
	action.clearDraft = false;
	action.options.starsApproved = starsApproved;

	// Paid messages are confirmed as the official ones.
	const auto resend = [=](int approved) {
		Repeat(session, ids, commentsRootId, show, payment, approved);
	};
	if (!payment->check(
			show,
			history->peer,
			action.options,
			int(items.size()),
			resend)) {
		return;
	}
	if (item->topic()) {
		// Goes to the topic.
	} else if (commentsRootId) {
		action.replyTo.messageId = { history->peer->id, commentsRootId };
		action.replyTo.topicRootId = commentsRootId;
	} else if (history->peer->isMonoforum()) {
		action.replyTo.monoforumPeerId = item->sublistPeerId();
	}
	session->api().forwardMessages({
		.items = std::move(items),
		.options = Data::ForwardOptions::NoSenderNames,
	}, action);
	session->data().sendHistoryChangeNotifications();
}

// Not in the subfolders: the app doesn't make them, the user does.
[[nodiscard]] bool InFolder(const QString &path, const QString &folder) {
	const auto parent = QFileInfo(path).canonicalPath();
	const auto root = QDir(folder).canonicalPath();
	return !parent.isEmpty()
		&& !root.isEmpty()
		&& !parent.compare(root, Qt::CaseInsensitive);
}

// The files that this app has downloaded to the folders that it has made
// itself. A file in a place chosen by the user ("Save as", an own download
// folder) and the original of a file sent from here are never touched.
[[nodiscard]] QStringList DownloadedPaths(not_null<DocumentData*> document) {
	auto candidates = Core::App().downloadManager().tghubPaths(document);
	const auto path = document->tghubDownloadedPath();
	if (!path.isEmpty() && path == document->filepath(true)) {
		candidates.push_back(path);
	}
	if (candidates.isEmpty()) {
		return candidates;
	}
	const auto session = &document->session();
	const auto downloads = File::DefaultDownloadPath(session);
	const auto temp = session->local().tempDirectory();
	auto result = QStringList();
	for (const auto &candidate : candidates) {
		if ((InFolder(candidate, downloads) || InFolder(candidate, temp))
			&& !result.contains(candidate)) {
			result.push_back(candidate);
		}
	}
	return result;
}

[[nodiscard]] bool CanClear(not_null<HistoryItem*> item) {
	const auto media = item->media();
	if (!media
		|| media->webpage()
		|| media->ttlSeconds()
		|| item->isSending()) {
		return false;
	} else if (const auto document = media->document()) {
		if (document->sticker() || document->uploading()) {
			return false;
		} else if (document->loadedInMediaCache()
			|| !DownloadedPaths(document).isEmpty()) {
			return true;
		}
		const auto view = document->activeMediaView();
		return view
			&& !view->bytes().isEmpty()
			&& document->filepath(true).isEmpty();
	} else if (const auto photo = media->photo()) {
		const auto view = photo->activeMediaView();
		return !photo->uploading() && view && view->loaded();
	}
	return false;
}

void Clear(not_null<HistoryItem*> item) {
	if (!CanClear(item)) {
		return;
	}
	if (const auto document = item->media()->document()) {
		for (const auto &path : DownloadedPaths(document)) {
			QFile(path).remove();
		}
		document->tghubClearDownloaded();
	} else if (const auto photo = item->media()->photo()) {
		photo->tghubClearDownloaded();
	}
	item->history()->owner().requestItemViewRefresh(item);
}

struct DetailsRow {
	Phrase title;
	QString value;
	QString copy;
};

[[nodiscard]] QString FormatDate(TimeId date) {
	const auto parsed = base::unixtime::parse(date);
	return tr::lng_mediaview_date_time(
		tr::now,
		lt_date,
		langDayOfMonthFull(parsed.date()),
		lt_time,
		Interface::FormatTimeWithSeconds(parsed.time()));
}

[[nodiscard]] std::vector<DetailsRow> CollectDetails(
		not_null<HistoryItem*> item) {
	auto result = std::vector<DetailsRow>();
	const auto add = [&](Phrase title, QString value, QString copy = {}) {
		if (!value.isEmpty()) {
			result.push_back({ title, value, copy.isEmpty() ? value : copy });
		}
	};
	const auto addCount = [&](Phrase title, int64 count) {
		if (count > 0) {
			add(
				title,
				Lang::FormatCountDecimal(count),
				QString::number(count));
		}
	};
	const auto addFile = [&](QString name, int64 size, int32 dcId) {
		add(Phrase::DetailsFile, name);
		if (size > 0) {
			add(Phrase::DetailsSize, Ui::FormatSizeText(size));
		}
		if (dcId > 0) {
			add(Phrase::DetailsFileDc, u"DC %1"_q.arg(dcId));
		}
	};

	// A kept copy has an own id here, the message had another one.
	const auto original = MessageHistory::CopyOriginalId(item);
	const auto id = original ? original : item->id;
	add(Phrase::DetailsMessageId, QString::number(id.bare));
	add(Phrase::DetailsSent, FormatDate(item->date()));
	if (const auto edited = item->Get<HistoryMessageEdited>()) {
		if (edited->date > 0) {
			add(Phrase::DetailsEdited, FormatDate(edited->date));
		}
	}
	if (const auto forwarded = item->Get<HistoryMessageForwarded>()) {
		if (forwarded->originalDate > 0) {
			add(
				Phrase::DetailsForwarded,
				FormatDate(forwarded->originalDate));
		}
	}
	const auto peer = item->history()->peer;
	const auto from = (item->out() && peer->isUser())
		? not_null<PeerData*>(peer->session().user())
		: item->from();
	add(Phrase::DetailsSenderId, Interface::FormatPeerId(from));
	add(Phrase::DetailsChatId, Interface::FormatPeerId(peer));
	if (const auto views = item->Get<HistoryMessageViews>()) {
		addCount(Phrase::DetailsViews, views->views.count);
		addCount(Phrase::DetailsForwards, views->forwardsCount);
	}
	const auto media = (item->media() && !item->media()->webpage())
		? item->media()
		: nullptr;
	if (const auto document = media ? media->document() : nullptr) {
		addFile(
			document->filename(),
			document->size,
			document->tghubDcId());
	} else if (const auto photo = media ? media->photo() : nullptr) {
		addFile(
			QString(),
			photo->imageByteSize(Data::PhotoSize::Large),
			photo->tghubDcId());
	}
	return result;
}

void DetailsBox(
		not_null<Ui::GenericBox*> box,
		std::shared_ptr<ChatHelpers::Show> show,
		std::vector<DetailsRow> rows) {
	box->setTitle(Value(Phrase::MenuDetails));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();
	for (const auto &row : rows) {
		Settings::AddButtonWithLabel(
			content,
			Value(row.title),
			rpl::single(row.value),
			st::settingsButtonNoIcon
		)->setClickedCallback([=, copy = row.copy] {
			TextUtilities::SetClipboardText({ copy });
			show->showToast(tr::lng_text_copied(tr::now));
		});
	}
	Ui::AddSkip(content);
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

void AddDetails(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item,
		std::shared_ptr<ChatHelpers::Show> show) {
	if ((!item->isRegular() && !MessageHistory::IsCopy(item))
		|| item->isSponsored()
		|| !Has(Option::MenuDetails)) {
		return;
	}
	const auto id = item->fullId();
	const auto session = &item->history()->session();
	menu->addAction(Text(Phrase::MenuDetails), [=] {
		if (const auto item = session->data().message(id)) {
			show->showBox(Box(DetailsBox, show, CollectDetails(item)));
		}
	}, &st::menuIconInfo);
}

} // namespace

void AddSaveAction(
		not_null<Ui::PopupMenu*> menu,
		const Request &request,
		std::shared_ptr<ChatHelpers::Show> show) {
	if (!request.item
		|| !Has(Option::MenuSave)
		|| request.item->history()->peer->isSelf()) {
		return;
	}
	const auto items = CollectItems(request);
	if (items.empty() || !ranges::all_of(items, CanSendOn)) {
		return;
	}
	const auto ids = request.item->history()->owner().itemsToIds(items);
	menu->addAction(Text(Phrase::MenuSave), [=] {
		Window::ForwardToSelf(show, { .ids = ids });
	}, &st::menuIconSavedMessages);
}

void AddOwnActions(
		not_null<Ui::PopupMenu*> menu,
		const Request &request,
		std::shared_ptr<ChatHelpers::Show> show) {
	if (!request.item) {
		return;
	}
	const auto item = not_null(request.item);
	const auto session = &item->history()->session();
	const auto items = CollectItems(request);
	const auto ids = session->data().itemsToIds(items);
	if (request.canRepeat
		&& Has(Option::MenuRepeat)
		&& !items.empty()
		&& ranges::all_of(items, CanSendOn)
		&& Data::CanSendAnything(ThreadOf(items.front()))) {
		const auto rootId = request.commentsRootId;
		menu->addAction(Text(Phrase::MenuRepeat), [=] {
			const auto payment = std::make_shared<SendPaymentHelper>();
			Repeat(session, ids, rootId, show, payment);
		}, &st::menuIconReplace);
	}
	if (Has(Option::MenuClear) && ranges::any_of(items, CanClear)) {
		menu->addAction(Text(Phrase::MenuClear), [=] {
			for (const auto &id : ids) {
				if (const auto item = session->data().message(id)) {
					Clear(item);
				}
			}
		}, &st::menuIconClear);
	}
	MessageHistory::AddMessageActions(menu, item, show);
	AddDetails(menu, request.part ? not_null(request.part) : item, show);
}

bool ShowsCopyPhoto(const HistoryItem *item) {
	const auto media = item ? item->media() : nullptr;
	return Has(Option::MenuCopyPhoto)
		&& !(media && media->ttlSeconds())
		&& !(item && MessageHistory::IsCopy(item));
}

bool ShowsReport(not_null<const HistoryItem*> item) {
	return Has(Option::MenuReport) || item->isSponsored();
}

} // namespace TGHub::MessageMenu
