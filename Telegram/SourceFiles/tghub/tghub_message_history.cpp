/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_message_history.h"

#include "base/unixtime.h"
#include "chat_helpers/compose/compose_show.h"
#include "core/application.h"
#include "core/click_handler_types.h"
#include "core/version.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_forum_topic.h"
#include "data/data_groups.h"
#include "data/data_message_reaction_id.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/history_item_edition.h"
#include "history/admin_log/history_admin_log_item.h"
#include "history/view/history_view_cursor_state.h"
#include "history/view/history_view_element.h"
#include "lang/lang_keys.h"
#include "apiwrap.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "data/data_document_media.h"
#include "storage/details/storage_file_utilities.h"
#include "storage/file_download.h"
#include "storage/storage_encryption.h"
#include "storage/serialize_document.h"
#include "storage/storage_account.h"
#include "tghub/tghub_exceptions.h"
#include "tghub/tghub_hide_read.h"
#include "tghub/tghub_interface.h"
#include "tghub/tghub_lang.h"
#include "tghub/tghub_message_history_state.h"
#include "tghub/tghub_saving.h"
#include "tghub/tghub_sync_lang.h"
#include "tghub/tghub_sync_open.h"
#include "tghub/tghub_sync_translate.h"
#include "ui/boxes/confirm_box.h"
#include "ui/chat/chat_style.h"
#include "ui/chat/chat_theme.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/text/text_utilities.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/vertical_list.h"
#include "ui/wrap/vertical_layout.h"
#include "window/section_widget.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_chat.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtGui/QGuiApplication>
#include <QtGui/QClipboard>

namespace TGHub::MessageHistory {

struct BeforeEdit::Was {
	FullMsgId id;
	TextWithEntities text;
	std::unique_ptr<Data::Media> media;
	TimeId editDate = 0;
};

using namespace Storage::details;

namespace {

const auto kIndexName = u"index"_q;
constexpr auto kIndexVersion = quint32(4);
constexpr auto kRecordSizeHint = 256;
constexpr auto kSaveDelay = crl::time(1000);
constexpr auto kSaveToPassDelay = crl::time(200);
constexpr auto kSaveRetryDelay = crl::time(10 * 1000);
constexpr auto kReadRetryFirst = crl::time(10 * 1000);
constexpr auto kReadRetryLast = crl::time(10 * 60 * 1000);
constexpr auto kTranslucentOpacity = 0.5;
constexpr auto kCleanupDelay = crl::time(10 * 1000);
constexpr auto kCleanupPeriod = crl::time(24 * 60 * 60 * 1000);
// Clearing the history on the server comes back as a channel update.
constexpr auto kClearedSuppress = TimeId(60);
constexpr auto kDeletedListLimit = 200;

// What another device erased stays so, also if this one saves it itself.
constexpr auto kErasedFlags = quint32(RecordFlag::Erased)
	| RecordFlag::MediaErased
	| RecordFlag::MediaHidden;

constexpr auto kChunkTag = uint64(0x5447480000000000ULL);

enum class MediaKind : quint32 {
	None,
	Photo,
	Document,
};

bool KeepingForMe = false;
bool ErasingEverywhere = false;
const BeforeEdit::Was *EditedItem = nullptr;

[[nodiscard]] int32 PhotoDc(not_null<PhotoData*> photo) {
	for (const auto size : {
			Data::PhotoSize::Large,
			Data::PhotoSize::Thumbnail,
			Data::PhotoSize::Small }) {
		const auto &data = photo->location(size).file().data;
		if (const auto storage = std::get_if<StorageFileLocation>(&data)) {
			return storage->dcId();
		}
	}
	return 0;
}

[[nodiscard]] QByteArray SerializeMedia(Data::Media *media) {
	const auto photo = media ? media->photo() : nullptr;
	const auto document = media ? media->document() : nullptr;
	if (!photo && !document) {
		return QByteArray();
	}
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	if (photo) {
		const auto input = photo->mtpInput();
		if (input.type() != mtpc_inputPhoto) {
			return QByteArray();
		}
		const auto &data = input.c_inputPhoto();
		stream
			<< quint32(MediaKind::Photo)
			<< quint64(data.vid().v)
			<< quint64(data.vaccess_hash().v)
			<< data.vfile_reference().v
			<< qint32(photo->date())
			<< qint32(PhotoDc(photo))
			<< photo->inlineThumbnailBytes();
		for (const auto size : {
				Data::PhotoSize::Small,
				Data::PhotoSize::Thumbnail,
				Data::PhotoSize::Large }) {
			stream
				<< photo->location(size).serialize()
				<< qint32(photo->imageByteSize(size));
		}
	} else {
		stream << quint32(MediaKind::Document);
		Serialize::Document::writeToStream(stream, document);
	}
	return result;
}

[[nodiscard]] QString Folder(not_null<Main::Account*> account) {
	return account->local().basePath() + u"tghub/"_q;
}

// Those of "now" win, see Unite() for one record.
void Unite(Chat &now, Chat &&was) {
	for (auto &[id, record] : was.records) {
		const auto i = now.records.find(id);
		if (i == end(now.records)) {
			now.records.emplace(id, std::move(record));
		} else {
			Unite(i->second, std::move(record));
		}
	}
	for (const auto &hidden : was.hidden) {
		now.hidden.emplace(hidden);
	}
}

// False if not all of them could be read.
[[nodiscard]] bool ReadRecords(
		QDataStream &stream,
		quint32 version,
		Chat &to) {
	auto count = quint32();
	stream >> count;
	for (auto i = quint32(); i != count; ++i) {
		auto record = ReadRecord(stream, version);
		if (!record) {
			return false;
		}
		const auto id = record->id;
		to.records.emplace(id, std::move(*record));
	}
	if (version > 4) {
		to.hidden = ReadHidden(stream);
	}
	return (stream.status() == QDataStream::Ok);
}

void WriteRecords(QDataStream &stream, const Chat &chat) {
	stream << quint32(chat.records.size());
	for (const auto &[id, record] : chat.records) {
		WriteRecord(stream, record);
	}
	WriteHidden(stream, chat.hidden);
}

[[nodiscard]] TextWithEntities PreviousText(
		const TextWithEntities &text,
		bool formatting) {
	auto result = text;
	if (!formatting) {
		result.entities.clear();
	}
	return result;
}

// What a message we can't show as it was is about.
[[nodiscard]] QString DescribedMedia(
		Data::Media *media,
		const TextWithEntities &text) {
	if (!media || media->photo() || media->document()) {
		return QString();
	}
	const auto result = media->notificationText().text;
	return (result == text.text) ? QString() : result;
}

[[nodiscard]] bool HasMedia(Data::Media *media) {
	return media && (media->photo() || media->document());
}

[[nodiscard]] std::vector<Storage::Cache::Key> CacheKeys(Data::Media *media) {
	auto result = std::vector<Storage::Cache::Key>();
	const auto add = [&](Storage::Cache::Key key) {
		if (key.valid()) {
			result.push_back(key);
		}
	};
	if (const auto photo = media ? media->photo() : nullptr) {
		for (const auto size : {
				Data::PhotoSize::Small,
				Data::PhotoSize::Thumbnail,
				Data::PhotoSize::Large }) {
			add(photo->location(size).file().cacheKey());
		}
	} else if (const auto document = media ? media->document() : nullptr) {
		if (document->sticker()) {
			return result;
		}
		add(document->cacheKey());
		add(document->goodThumbnailCacheKey());
		add(document->thumbnailLocation().file().cacheKey());
		add(document->videoThumbnailLocation().file().cacheKey());
	}
	return result;
}

[[nodiscard]] int64 TextSize(const Record &record) {
	auto result = int64(record.text.text.size() + record.described.size());
	for (const auto &version : record.versions) {
		result += version.text.text.size() + version.described.size();
	}
	return result * int64(sizeof(QChar));
}

// Only of what an edit replaces: the picture of a link preview or of a game
// comes and changes by itself.
[[nodiscard]] uint64 MediaId(Data::Media *media) {
	if (!media
		|| media->webpage()
		|| media->game()
		|| media->invoice()
		|| media->poll()
		|| media->todolist()) {
		return 0;
	} else if (const auto photo = media->photo()) {
		return photo->id;
	} else if (const auto document = media->document()) {
		return document->id;
	}
	return 0;
}

[[nodiscard]] uint64 MediaId(const MTPMessageMedia *media) {
	if (!media) {
		return 0;
	}
	return media->match([](const MTPDmessageMediaPhoto &data) {
		const auto photo = data.vphoto();
		return (photo && photo->type() == mtpc_photo)
			? uint64(photo->c_photo().vid().v)
			: uint64(0);
	}, [](const MTPDmessageMediaDocument &data) {
		const auto document = data.vdocument();
		return (document && document->type() == mtpc_document)
			? uint64(document->c_document().vid().v)
			: uint64(0);
	}, [](const auto &) {
		return uint64(0);
	});
}

// The downloaded file of a document, if it is there and whole.
[[nodiscard]] QString LocalFile(not_null<DocumentData*> document) {
	const auto &location = document->location(true);
	if (location.isEmpty() || !location.accessEnable()) {
		return QString();
	}
	const auto path = location.name();
	location.accessDisable();
	return (QFileInfo(path).size() == document->size) ? path : QString();
}

[[nodiscard]] TextWithEntities WithInstead(
		TextWithEntities text,
		ShownMedia::Instead instead,
		const QString &link) {
	using Instead = ShownMedia::Instead;
	if (instead == Instead::Nothing) {
		return text;
	}
	auto result = TextWithEntities{ (instead == Instead::OnServer)
		? Text(SyncPhrase::MediaOnServer)
		: (instead == Instead::Elsewhere)
		? Text(SyncPhrase::MediaElsewhere)
		: Text(Phrase::MediaRemoved) };
	result.entities.push_back((instead == Instead::OnServer)
		? EntityInText(EntityType::CustomUrl, 0, result.text.size(), link)
		: EntityInText(EntityType::Italic, 0, result.text.size()));
	if (!text.text.isEmpty()) {
		result.append(u"\n"_q).append(std::move(text));
	}
	return result;
}

[[nodiscard]] std::vector<SavedReaction> SaveReactions(
		not_null<const HistoryItem*> item) {
	auto result = std::vector<SavedReaction>();
	for (const auto &reaction : item->reactions()) {
		if (reaction.id.paid() || !reaction.count) {
			continue;
		}
		result.push_back({
			.emoji = reaction.id.emoji(),
			.custom = reaction.id.custom(),
			.count = reaction.count,
		});
	}
	return result;
}

[[nodiscard]] std::optional<Forward> SaveForward(
		not_null<const HistoryItem*> item) {
	const auto forwarded = item->Get<HistoryMessageForwarded>();
	if (!forwarded || forwarded->story) {
		return std::nullopt;
	}
	const auto sender = forwarded->originalSender;
	const auto savedFromSender = forwarded->savedFromSender;
	return Forward{
		.sender = sender ? sender->id : PeerId(),
		.senderName = (sender
			? sender->name()
			: forwarded->originalHiddenSenderInfo
			? forwarded->originalHiddenSenderInfo->name
			: QString()),
		.date = forwarded->originalDate,
		.originalId = forwarded->originalId,
		.postAuthor = forwarded->originalPostAuthor,
		.psaType = forwarded->psaType,
		.savedFromPeer = (forwarded->savedFromPeer
			? forwarded->savedFromPeer->id
			: PeerId()),
		.savedFromMsgId = forwarded->savedFromMsgId,
		.savedFromSender = savedFromSender ? savedFromSender->id : PeerId(),
		.savedFromName = (savedFromSender
			? savedFromSender->name()
			: forwarded->savedFromHiddenSenderInfo
			? forwarded->savedFromHiddenSenderInfo->name
			: QString()),
		.savedDate = forwarded->savedFromDate,
		.savedOut = forwarded->savedFromOutgoing,
		.imported = forwarded->imported,
	};
}

// A peer we can't show by its id after a restart goes by its saved name.
[[nodiscard]] bool KnownPeer(not_null<Main::Session*> session, PeerId id) {
	const auto peer = id ? session->data().peerLoaded(id) : nullptr;
	return peer && peer->isLoaded();
}

[[nodiscard]] MTPMessageFwdHeader ForwardToMTP(
		not_null<Main::Session*> session,
		const Forward &forward) {
	using Flag = MTPDmessageFwdHeader::Flag;
	const auto byId = KnownPeer(session, forward.sender);
	const auto savedById = KnownPeer(session, forward.savedFromSender);
	const auto flags = (byId
			? Flag::f_from_id
			: forward.senderName.isEmpty()
			? Flag()
			: Flag::f_from_name)
		| (forward.originalId ? Flag::f_channel_post : Flag())
		| (forward.postAuthor.isEmpty() ? Flag() : Flag::f_post_author)
		| (forward.psaType.isEmpty() ? Flag() : Flag::f_psa_type)
		| ((forward.savedFromPeer && forward.savedFromMsgId)
			? (Flag::f_saved_from_peer | Flag::f_saved_from_msg_id)
			: Flag())
		| (savedById
			? Flag::f_saved_from_id
			: forward.savedFromName.isEmpty()
			? Flag()
			: Flag::f_saved_from_name)
		| (forward.savedDate ? Flag::f_saved_date : Flag())
		| (forward.savedOut ? Flag::f_saved_out : Flag())
		| (forward.imported ? Flag::f_imported : Flag());
	return MTP_messageFwdHeader(
		MTP_flags(flags),
		byId ? peerToMTP(forward.sender) : MTPPeer(),
		MTP_string(forward.senderName),
		MTP_int(forward.date),
		MTP_int(int32(forward.originalId.bare)),
		MTP_string(forward.postAuthor),
		forward.savedFromPeer ? peerToMTP(forward.savedFromPeer) : MTPPeer(),
		MTP_int(int32(forward.savedFromMsgId.bare)),
		savedById ? peerToMTP(forward.savedFromSender) : MTPPeer(),
		MTP_string(forward.savedFromName),
		MTP_int(forward.savedDate),
		MTP_string(forward.psaType));
}

[[nodiscard]] MTPMessageReactions ReactionsToMTP(
		const std::vector<SavedReaction> &reactions) {
	auto results = QVector<MTPReactionCount>();
	for (const auto &reaction : reactions) {
		const auto id = reaction.custom
			? Data::ReactionId{ reaction.custom }
			: Data::ReactionId{ reaction.emoji };
		results.push_back(MTP_reactionCount(
			MTP_flags(0),
			MTPint(), // chosen_order
			Data::ReactionToMTP(id),
			MTP_int(reaction.count)));
	}
	return MTP_messageReactions(
		MTP_flags(0),
		MTP_vector<MTPReactionCount>(std::move(results)),
		MTPVector<MTPMessagePeerReaction>(),
		MTPVector<MTPMessageReactor>());
}

void SaveReply(Record &record, not_null<const HistoryItem*> item) {
	record.replyTo = item->replyToId();
	record.replyPeer = PeerId();
	record.topicRootId = item->topicRootId();
	const auto reply = item->Get<HistoryMessageReply>();
	if (!reply || !record.replyTo) {
		return;
	}
	const auto &fields = reply->fields();
	if (fields.externalPeerId) {
		if (fields.externalPeerId != item->history()->peer->id) {
			record.replyPeer = fields.externalPeerId;
		}
	} else if (fields.externalSenderId
		|| !fields.externalSenderName.isEmpty()) {
		record.replyTo = MsgId(); // In a chat that I can't see.
	}
}

// Nothing if it isn't a reply: an empty MTP value has no type, and asking for
// it is a failed assertion. Nor for a message of another chat: Telegram would
// be asked for it.
[[nodiscard]] std::optional<MTPMessageReplyHeader> ReplyToMTP(
		const Record &record) {
	using Flag = MTPDmessageReplyHeader::Flag;
	const auto topic = record.topicRootId;
	const auto inTopic = topic && (topic != MsgId(Data::ForumTopic::kGeneralId));
	const auto to = (record.replyTo && !record.replyPeer)
		? record.replyTo
		: inTopic
		? topic
		: MsgId();
	if (!to) {
		return std::nullopt;
	}
	const auto top = (inTopic && to != topic) ? topic : MsgId();
	return MTP_messageReplyHeader(
		MTP_flags(Flag::f_reply_to_msg_id
			| (top ? Flag::f_reply_to_top_id : Flag())
			| (inTopic ? Flag::f_forum_topic : Flag())),
		MTP_int(int32(to.bare)),
		MTPPeer(), // reply_to_peer_id
		MTPMessageFwdHeader(), // reply_from
		MTPMessageMedia(), // reply_media
		MTP_int(int32(top.bare)),
		MTPstring(), // quote_text
		MTPVector<MTPMessageEntity>(), // quote_entities
		MTPint(), // quote_offset
		MTPint(), // todo_item_id
		MTPbytes(), // poll_option
		MTPVector<MTPRichText>()); // quote_rich
}

struct ItemDescriptor {
	MsgId id = 0;
	MessageFlags localFlags = 0;
	const Record *record = nullptr;
	TimeId date = 0;
	TextWithEntities text;
	PhotoData *photo = nullptr;
	DocumentData *document = nullptr;
	const std::vector<SavedReaction> *reactions = nullptr;
	PeerId from = 0;
	bool spoiler = false;
	// A copy in the chat, not a version in "Edit history".
	bool copy = false;
};

// The message as the server would send it, so that the forward header,
// reply and reactions come out the same as on the original.
[[nodiscard]] not_null<HistoryItem*> MakeItem(
		not_null<History*> history,
		ItemDescriptor &&descriptor) {
	const auto &record = *descriptor.record;
	const auto session = &history->session();
	const auto peer = history->peer;
	const auto reactions = (descriptor.reactions
		&& !descriptor.reactions->empty()
		&& !peer->isSelf())
		? descriptor.reactions
		: nullptr;
	const auto reply = ReplyToMTP(record);
	const auto copy = descriptor.copy;
	const auto views = copy ? record.views : 0;
	const auto editDate = copy ? record.editDate : TimeId();
	// Without its media a copy isn't a part of the album any more.
	const auto groupedId = (copy
		&& (descriptor.photo || descriptor.document))
		? record.groupedId
		: uint64();
	using Flag = MTPDmessage::Flag;
	const auto flags = Flag::f_from_id
		| ((record.flags & RecordFlag::Out) ? Flag::f_out : Flag())
		| ((record.flags & RecordFlag::Post) ? Flag::f_post : Flag())
		| (record.postAuthor.isEmpty() ? Flag() : Flag::f_post_author)
		| (groupedId ? Flag::f_grouped_id : Flag())
		| (reply ? Flag::f_reply_to : Flag())
		| (record.forward ? Flag::f_fwd_from : Flag())
		| (reactions ? Flag::f_reactions : Flag())
		| (views ? Flag::f_views : Flag())
		| (editDate ? Flag::f_edit_date : Flag());
	const auto data = MTP_message(
		MTP_flags(flags),
		MTP_int(0), // id
		peerToMTP(record.from
			? record.from
			: descriptor.from
			? descriptor.from
			: peer->id),
		MTPint(), // from_boosts_applied
		MTPstring(), // from_rank
		peerToMTP(peer->id),
		MTPPeer(), // saved_peer_id
		(record.forward
			? ForwardToMTP(session, *record.forward)
			: MTPMessageFwdHeader()),
		MTPlong(), // via_bot_id
		MTPlong(), // via_business_bot_id
		MTPPeer(), // guestchat_via_from
		reply.value_or(MTPMessageReplyHeader()),
		MTP_int(descriptor.date),
		MTP_string(),
		MTP_messageMediaEmpty(),
		MTPReplyMarkup(),
		MTPVector<MTPMessageEntity>(),
		MTP_int(views),
		MTPint(), // forwards
		MTPMessageReplies(),
		MTP_int(editDate),
		MTP_string(record.postAuthor),
		MTP_long(groupedId),
		(reactions ? ReactionsToMTP(*reactions) : MTPMessageReactions()),
		MTPVector<MTPRestrictionReason>(),
		MTPint(), // ttl_period
		MTPint(), // quick_reply_shortcut_id
		MTPlong(), // effect
		MTPFactCheck(),
		MTPint(), // report_delivery_until_date
		MTPlong(), // paid_message_stars
		MTPSuggestedPost(),
		MTPint(), // schedule_repeat_period
		MTPstring(), // summary_from_language
		MTPRichMessage());
	const auto result = history->makeMessage(
		descriptor.id,
		data.c_message(),
		descriptor.localFlags);
	if (const auto photo = descriptor.photo) {
		result->overrideMedia(std::make_unique<Data::MediaPhoto>(
			result,
			not_null<PhotoData*>(photo),
			Data::MediaPhoto::Args{ .spoiler = descriptor.spoiler }));
	} else if (const auto document = descriptor.document) {
		const auto video = document->video();
		result->overrideMedia(std::make_unique<Data::MediaFile>(
			result,
			not_null<DocumentData*>(document),
			Data::MediaFile::Args{
				.hasQualitiesList = video && !video->qualities.empty(),
				.skipPremiumEffect = !session->premium(),
				.spoiler = descriptor.spoiler,
			}));
	}
	result->setText(std::move(descriptor.text));
	return result;
}

[[nodiscard]] auto &States() {
	static auto result = base::flat_map<
		not_null<Main::Session*>,
		std::unique_ptr<State>>();
	return result;
}

// Reads a downloaded file kept in chunks, for playing, opening and saving.
class FileLoader final
	: public Media::Streaming::Loader
	, public base::has_weak_ptr {
public:
	FileLoader(
		base::weak_ptr<State> state,
		std::vector<Storage::Cache::Key> chunks,
		int64 size,
		Storage::Cache::Key baseKey);

	[[nodiscard]] Storage::Cache::Key baseCacheKey() const override;
	[[nodiscard]] int64 size() const override;
	void load(int64 offset) override;
	void cancel(int64 offset) override;
	void resetPriorities() override;
	void setPriority(int priority) override;
	void stop() override;
	void tryRemoveFromQueue() override;
	[[nodiscard]] auto parts() const
	-> rpl::producer<Media::Streaming::LoadedPart> override;
	[[nodiscard]] auto speedEstimate() const
	-> rpl::producer<Media::Streaming::SpeedEstimate> override;
	void attachDownloader(
		not_null<Storage::StreamedFileDownloader*> downloader) override;
	void clearAttachedDownloader() override;

private:
	void loadOnMain(int64 offset);
	void requestNext();
	void chunkLoaded(int index, QByteArray &&bytes);
	void send(int64 offset);
	void fail();

	const base::weak_ptr<State> _state;
	const std::vector<Storage::Cache::Key> _chunks;
	const int64 _size = 0;
	const Storage::Cache::Key _baseKey;
	base::flat_set<int64> _waiting;
	QByteArray _chunk;
	int _chunkIndex = -1;
	int _requested = -1;
	rpl::event_stream<Media::Streaming::LoadedPart> _parts;

};

FileLoader::FileLoader(
	base::weak_ptr<State> state,
	std::vector<Storage::Cache::Key> chunks,
	int64 size,
	Storage::Cache::Key baseKey)
: _state(std::move(state))
, _chunks(std::move(chunks))
, _size(size)
, _baseKey(baseKey) {
}

Storage::Cache::Key FileLoader::baseCacheKey() const {
	return _baseKey;
}

int64 FileLoader::size() const {
	return _size;
}

void FileLoader::load(int64 offset) {
	crl::on_main(this, [=] {
		loadOnMain(offset);
	});
}

void FileLoader::loadOnMain(int64 offset) {
	if (offset / kFileChunk == _chunkIndex) {
		send(offset);
		return;
	}
	_waiting.emplace(offset);
	requestNext();
}

void FileLoader::requestNext() {
	if (_requested >= 0 || _waiting.empty()) {
		return;
	}
	const auto index = int(_waiting.front() / kFileChunk);
	const auto state = _state.get();
	if (!state || index >= int(_chunks.size())) {
		fail();
		return;
	}
	_requested = index;
	const auto weak = base::make_weak(this);
	state->readChunk(_chunks[index], [=](QByteArray &&bytes) {
		crl::on_main(weak, [=, bytes = std::move(bytes)]() mutable {
			chunkLoaded(index, std::move(bytes));
		});
	});
}

void FileLoader::chunkLoaded(int index, QByteArray &&bytes) {
	_requested = -1;
	const auto expected = std::min(kFileChunk, _size - index * kFileChunk);
	if (bytes.size() != expected) {
		fail();
		return;
	}
	_chunk = std::move(bytes);
	_chunkIndex = index;
	for (const auto offset : base::take(_waiting)) {
		if (offset / kFileChunk == index) {
			send(offset);
		} else {
			_waiting.emplace(offset);
		}
	}
	requestNext();
}

void FileLoader::send(int64 offset) {
	const auto from = offset - _chunkIndex * kFileChunk;
	auto bytes = _chunk.mid(from, kPartSize);
	if (bytes.isEmpty()) {
		fail();
		return;
	}
	_parts.fire({ offset, std::move(bytes) });
}

void FileLoader::fail() {
	_waiting.clear();
	_parts.fire({ Media::Streaming::LoadedPart::kFailedOffset });
}

void FileLoader::cancel(int64 offset) {
	crl::on_main(this, [=] {
		_waiting.remove(offset);
	});
}

void FileLoader::resetPriorities() {
}

void FileLoader::setPriority(int priority) {
}

void FileLoader::stop() {
	crl::on_main(this, [=] {
		_waiting.clear();
	});
}

void FileLoader::tryRemoveFromQueue() {
}

auto FileLoader::parts() const
-> rpl::producer<Media::Streaming::LoadedPart> {
	return _parts.events();
}

auto FileLoader::speedEstimate() const
-> rpl::producer<Media::Streaming::SpeedEstimate> {
	return rpl::never<Media::Streaming::SpeedEstimate>();
}

void FileLoader::attachDownloader(
		not_null<Storage::StreamedFileDownloader*> downloader) {
}

void FileLoader::clearAttachedDownloader() {
}

} // namespace

State::State(not_null<Main::Session*> session)
: _session(session)
, _folder(Folder(&session->account()))
, _key(session->local().peekLegacyLocalKey())
, _archive(_folder, _key)
, _settings(Saving::Value(session))
, _saveTimer([=] { readAgain(); save(); })
, _cleanupTimer([=] { cleanup(); })
, _readTimer([=] { readAgain(); })
, _readDelay(kReadRetryFirst) {
	if (!readIndex()) {
		LOG(("TGHub Error: Could not read the message history index."));
		_indexUnread = true;
		_readTimer.callOnce(_readDelay);
	}
	readLater();
	_session->data().itemRemoved(
	) | rpl::on_next([=](not_null<const HistoryItem*> item) {
		_copies.remove(item);
		originalRemoved(item);
	}, _lifetime);
	_cleanupTimer.callOnce(kCleanupDelay);
}

State::~State() {
	if (hasUnread()) {
		[[maybe_unused]] const auto last = readUnread();
	}
	if (_saveTimer.isActive() || !_dirty.empty()) {
		save();
	}
	writeLater();
}

const Saving::Settings &State::settings() const {
	return _settings.current();
}

bool State::readIndex() {
	if (!_key) {
		return true;
	}
	auto flags = std::optional<quint32>();
	auto chats = std::vector<std::pair<PeerId, Chat>>();
	const auto result = _archive.read(kIndexName, kIndexVersion, [&](
			QDataStream &stream,
			quint32 version) {
		auto count = quint32();
		auto read = quint32();
		stream >> count;
		if (version > 3) {
			stream >> read;
		}
		if (stream.status() != QDataStream::Ok) {
			return false;
		}
		flags = read;
		for (auto i = quint32(); i != count; ++i) {
			auto peer = quint64();
			auto key = quint64();
			auto kind = qint32(-1);
			auto changed = qint32();
			auto gone = qint32();
			auto leaves = qint32();
			stream >> peer >> key;
			if (version > 1) {
				stream >> kind;
			}
			if (version > 2) {
				stream >> changed >> gone;
			}
			if (version > 3) {
				stream >> leaves;
			}
			if (stream.status() != QDataStream::Ok) {
				return false;
			}
			auto chat = Chat{
				.file = key,
				.changed = changed,
				.gone = (gone != 0),
				.leaves = (leaves != 0),
			};
			if (kind >= 0 && kind <= int(Saving::Kind::Channels)) {
				chat.kind = Saving::Kind(kind);
			}
			chats.emplace_back(DeserializePeerId(peer), std::move(chat));
		}
		return true;
	});
	if (result == ArchiveFiles::Result::Unread) {
		return false;
	} else if (result == ArchiveFiles::Result::Damaged) {
		LOG(("TGHub Error: The message history index is damaged."));
		if (!flags) {
			flags = CleanupPaused; // It may have been, nothing tells.
		}
		_indexDirty = true;
		_saveTimer.callOnce(kSaveDelay);
	}
	_indexFlags |= flags.value_or(0);
	auto known = base::flat_set<QString>();
	for (const auto &[peer, read] : chats) {
		// Some may have been saved since the start, see readUnread().
		auto &chat = _chats[peer];
		chat.file = read.file;
		chat.changed = std::max(chat.changed, read.changed);
		chat.gone = chat.gone || read.gone;
		chat.leaves = chat.leaves || read.leaves;
		if (!chat.kind) {
			chat.kind = read.kind;
		}
		known.emplace(ToFilePart(read.file));
	}
	if (const auto unknown = _archive.countUnknown(known)) {
		LOG(("TGHub Error: %1 files of saved messages aren't in the index."
			).arg(unknown));
	}
	return true;
}

bool State::writeIndex(bool sync) {
	auto count = quint32();
	for (const auto &[peer, chat] : _chats) {
		if (chat.file) {
			++count;
		}
	}
	auto data = EncryptedDescriptor(12 + count * 32);
	data.stream << kIndexVersion << count << _indexFlags;
	for (const auto &[peer, chat] : _chats) {
		if (chat.file) {
			data.stream
				<< quint64(SerializePeerId(peer))
				<< quint64(chat.file)
				<< qint32(chat.kind ? int(*chat.kind) : -1)
				<< qint32(chat.changed)
				<< qint32(chat.gone ? 1 : 0)
				<< qint32(chat.leaves ? 1 : 0);
		}
	}
	_indexDirty = !_archive.write(kIndexName, data, sync);
	return !_indexDirty;
}

Chat &State::chat(PeerId peer) {
	auto &result = _chats[peer];
	if (!result.loaded) {
		load(peer, result);
	}
	return result;
}

bool State::read(PeerId peer, const Chat &from, Chat &to) {
	if (_indexUnread) {
		return false;
	} else if (!from.file || !_key) {
		return true;
	}
	const auto result = _archive.read(ToFilePart(from.file), kChatVersion, [&](
			QDataStream &stream,
			quint32 version) {
		return ReadRecords(stream, version, to);
	});
	if (result == ArchiveFiles::Result::Damaged) {
		LOG(("TGHub Error: Saved messages of a chat are damaged, %1 are read."
			).arg(to.records.size()));
		changed(peer);
	}
	return (result != ArchiveFiles::Result::Unread);
}

void State::load(PeerId peer, Chat &chat) {
	chat.loaded = true;
	auto was = Chat();
	if (!read(peer, chat, was)) {
		LOG(("TGHub Error: Could not read saved messages of a chat."));
		chat.unread = true;
		if (!_readTimer.isActive()) {
			_readTimer.callOnce(_readDelay);
		}
		return;
	}
	chat.records = std::move(was.records);
	chat.hidden = std::move(was.hidden);
	if (chat.leaves) {
		leaveSync(peer, chat, false);
	}
}

// What couldn't be read before, with what was saved meanwhile.
std::vector<PeerId> State::readUnread() {
	auto result = std::vector<PeerId>();
	if (_indexUnread) {
		if (!readIndex()) {
			return result;
		}
		_indexUnread = false;
		_indexDirty = true;
		if (base::take(_allLeave)) {
			for (auto &[peer, chat] : _chats) {
				chat.leaves = true;
			}
		}
	}
	for (auto &[peer, chat] : _chats) {
		if (!chat.unread) {
			continue;
		}
		auto was = Chat();
		if (!read(peer, chat, was)) {
			continue;
		}
		chat.unread = false;
		Unite(chat, std::move(was));
		result.push_back(peer);
	}
	return result;
}

void State::readAgain() {
	if (!hasUnread()) {
		return;
	}
	const auto peers = readUnread();
	for (const auto peer : peers) {
		auto &chat = _chats[peer];
		if (chat.leaves) {
			leaveSync(peer, chat, false);
		}
		if (const auto history = _session->data().historyLoaded(peer)) {
			chat.restored = false;
			restore(history);
			refreshRow(history, MsgId());
		}
	}
	if (!_indexUnread && (_indexDirty || !peers.empty())) {
		_saveTimer.callOnce(kSaveDelay);
	}
	if (hasUnread()) {
		_readTimer.callOnce(_readDelay);
		_readDelay = std::min(_readDelay * 2, kReadRetryLast);
	} else {
		_readDelay = kReadRetryFirst;
	}
	if (!peers.empty() && _sync) {
		_sync->archiveRead();
	}
}

bool State::hasUnread() const {
	return _indexUnread
		|| ranges::any_of(_chats, [](const auto &pair) {
			return pair.second.unread;
		});
}

// What was saved by the last run for files it couldn't read.
void State::readLater() {
	if (!_key) {
		return;
	}
	for (const auto &name : _archive.listLater()) {
		auto chats = std::vector<std::pair<PeerId, Chat>>();
		const auto result = _archive.read(name, kChatVersion, [&](
				QDataStream &stream,
				quint32 version) {
			auto count = quint32();
			stream >> count;
			for (auto i = quint32(); i != count; ++i) {
				auto peer = quint64();
				auto kind = qint32();
				stream >> peer >> kind;
				if (stream.status() != QDataStream::Ok) {
					return false;
				}
				auto chat = Chat();
				if (kind >= 0 && kind <= int(Saving::Kind::Channels)) {
					chat.kind = Saving::Kind(kind);
				}
				const auto good = ReadRecords(stream, version, chat);
				chats.emplace_back(DeserializePeerId(peer), std::move(chat));
				if (!good) {
					return false;
				}
			}
			return true;
		});
		if (result == ArchiveFiles::Result::Unread) {
			_laterUnread = true;
			continue; // Its name isn't used again, so the next start reads it.
		} else if (result == ArchiveFiles::Result::Good) {
			_laterRead.push_back(name);
		}
		for (auto &[peer, was] : chats) {
			auto &chat = this->chat(peer);
			if (!chat.kind) {
				chat.kind = was.kind;
			}
			Unite(chat, std::move(was));
			changed(peer);
		}
	}
}

// Beside the files that can't be read till the end. But nothing is written
// where a newer version has been.
void State::writeLater() {
	if (!_key || _archive.newer(kIndexName)) {
		return;
	}
	auto peers = std::vector<PeerId>();
	for (const auto &[peer, chat] : _chats) {
		if (chat.unread
			&& (!chat.records.empty() || !chat.hidden.empty())
			&& (!chat.file || !_archive.newer(ToFilePart(chat.file)))) {
			peers.push_back(peer);
		}
	}
	if (peers.empty()) {
		return;
	}
	auto data = EncryptedDescriptor(quint32(kRecordSizeHint));
	data.stream << kChatVersion << quint32(peers.size());
	for (const auto peer : peers) {
		const auto &chat = _chats[peer];
		data.stream
			<< quint64(SerializePeerId(peer))
			<< qint32(chat.kind ? int(*chat.kind) : -1);
		WriteRecords(data.stream, chat);
	}
	if (!_archive.write(_archive.nameLater(), data, true)) {
		LOG(("TGHub Error: Could not write what waits for unread files."));
		return;
	}
	// The new one has what these had, if nothing else waits.
	if (ranges::all_of(_dirty, [&](PeerId peer) {
		return ranges::contains(peers, peer);
	})) {
		for (const auto &name : base::take(_laterRead)) {
			_archive.clear(name);
		}
	}
}

void State::noteKind(not_null<PeerData*> peer) {
	if (!peer->isMinimalLoaded()) {
		return;
	}
	auto &chat = _chats[peer->id];
	const auto kind = Saving::KindOf(peer);
	if (chat.kind != kind) {
		chat.kind = kind;
		_indexDirty = true;
		_saveTimer.callOnce(kSaveDelay);
	}
}

auto State::kindOf(PeerId peer, const Chat &chat) const
-> std::optional<Saving::Kind> {
	if (chat.kind) {
		return chat.kind;
	} else if (peerIsUser(peer)) {
		return Saving::Kind::Private;
	} else if (peerIsChat(peer)) {
		return Saving::Kind::Groups;
	}
	const auto loaded = _session->data().peerLoaded(peer);
	return loaded
		? std::make_optional(Saving::KindOf(loaded))
		: std::nullopt;
}

void State::changed(PeerId peer) {
	_dirty.emplace(peer);
	if (_afterSave.empty() || !_saveTimer.isActive()) {
		_saveTimer.callOnce(kSaveDelay);
	}
}

void State::passSaved(Fn<void()> pass) {
	if (!_sync) {
		return;
	} else if (_dirty.empty() && _afterSave.empty()) {
		pass();
		return;
	} else if (_afterSave.empty()) {
		_saveTimer.callOnce(kSaveToPassDelay);
	}
	_afterSave.push_back(std::move(pass));
}

bool State::save(bool sync) {
	_saveTimer.cancel();
	// What was taken from another file has to be on the disk before that one
	// is removed, and what is passed on before it is.
	sync = sync || !_laterRead.empty() || !_afterSave.empty();
	if (!_key || _indexUnread) {
		return false; // What waits is written by readAgain().
	}
	auto failed = base::flat_set<PeerId>();
	auto unread = base::flat_set<PeerId>();
	auto emptied = std::vector<Storage::FileKey>();
	for (const auto peer : base::take(_dirty)) {
		const auto i = _chats.find(peer);
		if (i == end(_chats)) {
			continue;
		}
		auto &chat = i->second;
		if (chat.unread) {
			unread.emplace(peer);
			continue;
		} else if (chat.records.empty() && chat.hidden.empty()) {
			if (chat.file) {
				emptied.push_back(base::take(chat.file));
				_indexDirty = true;
			}
			continue;
		}
		if (!chat.file) {
			chat.file = GenerateKey(_folder);
		}
		chat.changed = base::unixtime::now();
		chat.gone = ranges::any_of(chat.records, [](const auto &pair) {
			return CountGone(pair.second) > 0;
		});
		_indexDirty = true;

		// With a size (a hint, the buffer grows): without one there is no
		// buffer to write to, only the reading side makes such a descriptor.
		auto data = EncryptedDescriptor(quint32(
			8 + chat.records.size() * kRecordSizeHint));
		data.stream << kChatVersion;
		WriteRecords(data.stream, chat);
		if (!_archive.write(ToFilePart(chat.file), data, sync)) {
			failed.emplace(peer);
		}
	}
	const auto written = !_indexDirty || writeIndex(sync);
	for (const auto key : emptied) {
		_archive.clear(ToFilePart(key));
	}
	for (const auto peer : unread) {
		_dirty.emplace(peer);
	}
	if (failed.empty() && written) {
		if (!hasUnread()) {
			for (const auto &name : base::take(_laterRead)) {
				_archive.clear(name);
			}
		}
		for (const auto &pass : base::take(_afterSave)) {
			pass();
		}
		return true;
	}
	LOG(("TGHub Error: Could not write saved messages."));
	for (const auto peer : failed) {
		_dirty.emplace(peer);
	}
	_saveTimer.callOnce(kSaveRetryDelay);
	return false;
}

void State::cleanup() {
	_cleanupTimer.callOnce(kCleanupPeriod);
	if (_indexUnread
		|| cleanupPaused()
		|| (_sync && _sync->holdsCleanup())) {
		return;
	}
	const auto &settings = this->settings();
	const auto now = base::unixtime::now();
	for (auto &[peer, chat] : _chats) {
		const auto kind = kindOf(peer, chat);
		const auto days = kind ? settings.retention(*kind) : 0;
		if (!days) {
			continue;
		} else if (!chat.loaded) {
			load(peer, chat);
		}
		if (chat.unread) {
			continue;
		}
		const auto till = now - TimeId(days) * 86400;
		auto removed = std::vector<MsgId>();
		for (const auto &[id, record] : chat.records) {
			// What another device erased goes when TGHub Sync says so, what
			// a disconnected one had when the person does.
			const auto waits = CountGone(record)
				|| (_sync && (record.flags & RecordFlag::Erased));
			if (record.changed < till && !waits) {
				removed.push_back(id);
			}
		}
		for (const auto id : removed) {
			forget(peer, id);
		}
	}
}

void State::forget(PeerId peer, MsgId original) {
	const auto i = _chats.find(peer);
	if (i == end(_chats)) {
		return;
	}
	const auto j = i->second.records.find(original);
	if (j == end(i->second.records)) {
		return;
	}
	dropStored(j->second);
	const auto topicRootId = j->second.topicRootId;
	i->second.records.erase(j);
	changed(peer);
	destroyCopy(peer, original);
	if (const auto history = _session->data().historyLoaded(peer)) {
		refreshRow(history, topicRootId);
	}
}

void State::destroyCopy(PeerId peer, MsgId original) {
	if (const auto copy = findCopy(peer, original)) {
		_copies.remove(copy);
		copy->destroy();
	}
}

HistoryItem *State::findCopy(PeerId peer, MsgId original) const {
	for (const auto &[item, copy] : _copies) {
		if (copy.peer == peer && copy.original == original) {
			return const_cast<HistoryItem*>(item.get());
		}
	}
	return nullptr;
}

HistoryItem *State::createCopy(
		not_null<History*> history,
		const Record &record) {
	const auto peer = history->peer->id;
	const auto shown = shownMedia(record);
	const auto result = MakeItem(history, {
		.id = _session->data().nextLocalMessageId(),
		.localFlags = MessageFlag::HistoryEntry | MessageFlag::Local,
		.record = &record,
		.date = record.date,
		.text = WithInstead(
			ShownText(record.described, record.text),
			shown.instead,
			Sync::DownloadLink(peer, record.id, 0)),
		.photo = shown.media.photo,
		.document = shown.media.document,
		.reactions = &record.reactions,
		.spoiler = shown.spoiler,
		.copy = true,
	});
	_copies.emplace(result, Copy{
		.peer = history->peer->id,
		.original = record.id,
	});
	// Not while it was being made: it had no media then, and its place in
	// the album is by the original id.
	history->owner().groups().registerMessage(result);
	return result;
}

void State::deleted(
		const std::vector<not_null<HistoryItem*>> &items,
		bool byMe,
		bool burned) {
	const auto now = base::unixtime::now();
	auto histories = base::flat_set<not_null<History*>>();
	auto erased = base::flat_map<PeerId, std::vector<Sync::MsgId>>();
	const auto wasCleared = [&](not_null<PeerData*> peer) {
		const auto i = _cleared.find(peer->id);
		return (i != end(_cleared)) && (i->second + kClearedSuppress > now);
	};
	for (const auto &item : items) {
		const auto history = item->history();
		const auto peer = history->peer;
		if (!byMe && !burned && item->isRegular() && !wasCleared(peer)) {
			// The copy was made by "Mark as viewed", now the message is
			// deleted. It may already be a service one, "expired".
			const auto known = record(item);
			if (known
				&& known->deleted
				&& !(known->flags & RecordFlag::Foreign)
				&& !WasDeleted(*known)) {
				auto &viewed = this->chat(peer->id).records[item->id];
				viewed.flags |= RecordFlag::BurnedRemoved;
				viewed.changed = viewed.deleted = now;
				changed(peer->id);
				passSaved([=, peer = peer->id, id = item->id] {
					passCopy(peer, id);
				});
				if (const auto copy = findCopy(peer->id, item->id)) {
					history->owner().requestItemViewRefresh(copy);
				}
				continue;
			}
		}
		if (byMe && copy(item)) {
			const auto original = _copies[item].original;
			if (_sync) {
				const auto &records = chat(peer->id).records;
				const auto i = records.find(original);
				if (i == end(records)) {
				} else if (!ErasingEverywhere) {
					hideHere(peer->id, i->second);
				} else if (const auto key = Sync::KeyFrom(
						peer->id,
						i->second)) {
					erased[peer->id].push_back(key->within());
				}
			}
			_copies.remove(item);
			forget(peer->id, original);
			continue;
		} else if (byMe && !KeepingForMe) {
			// Other devices of mine would take it for deleted by others.
			if (_sync && item->isRegular() && travels(peer->id)) {
				erased[peer->id].push_back({
					uint32(serverDate(item)),
					uint32(item->id.bare),
				});
				if (const auto copy = findCopy(peer->id, item->id)) {
					if (ranges::contains(items, not_null(copy))) {
						_copies.remove(copy); // Destroyed by the caller.
					}
				}
				forget(peer->id, item->id);
			}
			continue;
		} else if (!item->isRegular()
			|| item->isService()
			|| item->isSponsored()
			|| !(byMe
				? Saving::KeepsForMe(peer)
				: Saving::SavesDeleted(peer))) {
			continue;
		} else if (wasCleared(peer)) {
			continue;
		}
		const auto known = record(item);
		const auto foreign = known
			&& known->deleted
			&& (known->flags & RecordFlag::Foreign);
		if (known && known->deleted && !foreign) {
			continue;
		}
		const auto &settings = this->settings();
		const auto formatting = (settings.flags & Saving::Flag::Formatting);
		// Self-destructing media follows only "Save deleted" (as AyuGram).
		const auto selfDestructing = item->media()
			&& item->media()->ttlSeconds();
		const auto mediaHidden = known
			&& (known->flags & RecordFlag::MediaHidden);
		const auto withMedia = !mediaHidden
			&& (selfDestructing || Saving::SavesMedia(peer));
		const auto opened = selfDestructing
			&& !item->out()
			&& !item->isUnreadMedia();
		noteKind(peer);
		if (foreign) {
			destroyCopy(peer->id, item->id);
		}
		auto &chat = this->chat(peer->id);
		auto &record = chat.records[item->id];
		const auto kept = record.flags & (kErasedFlags
			| RecordFlag::NoForwards
			| RecordFlag::SelfDestruct);
		if (record.gone || (record.flags & RecordFlag::FileGone)) {
			record.file = std::nullopt; // It doesn't count any more.
		}
		record.gone = 0;
		record.goneBy.clear();
		const auto date = serverDate(item);
		record.id = item->id;
		record.date = item->date();
		record.serverDate = (date != record.date) ? date : TimeId();
		record.changed = now;
		record.deleted = now;
		record.from = item->from()->id;
		record.flags = kept
			| (byMe ? RecordFlag::KeptByMe : 0)
			| ((item->forbidsForward() || !peer->allowsForwarding())
				? RecordFlag::NoForwards
				: 0)
			| (selfDestructing ? RecordFlag::SelfDestruct : 0)
			| (item->out() ? RecordFlag::Out : 0)
			| (item->isPost() ? RecordFlag::Post : 0)
			| (burned
				? RecordFlag::Burned
				: opened
				? (RecordFlag::Burned | RecordFlag::BurnedUnsent)
				: 0);
		record.text = PreviousText(item->originalText(), formatting);
		record.described = DescribedMedia(
			item->media(),
			item->originalText());
		SaveReply(record, item);
		if (const auto signature = item->Get<HistoryMessageSigned>()) {
			record.postAuthor = signature->author;
		}
		record.groupedId = item->groupId().raw();
		record.forward = SaveForward(item);
		record.views = std::max(item->viewsCount(), 0);
		const auto edited = item->Get<HistoryMessageEdited>();
		record.editDate = (edited && !item->hideEditedBadge())
			? edited->date
			: TimeId();
		record.reactions = (settings.flags & Saving::Flag::Reactions)
			? SaveReactions(item)
			: std::vector<SavedReaction>();
		const auto media = item->media();
		record.media = withMedia ? SerializeMedia(media) : QByteArray();
		record.about = AboutMedia(media);
		if (!record.media.isEmpty() && media->webpage()) {
			record.flags |= RecordFlag::OfPreview;
		}
		record.kind = record.media.isEmpty()
			? UsageKind::Text
			: KindOf(media);
		if (!withMedia && HasMedia(media)) {
			record.flags |= RecordFlag::MediaRemoved;
		}
		changed(peer->id);
		passSaved([=, peer = peer->id, id = item->id] {
			passCopy(peer, id);
		});
		if (findCopy(peer->id, item->id)) {
			continue;
		} else if (record.media.isEmpty()) {
			if (IsShown(record)) {
				[[maybe_unused]] const auto copy = createCopy(
					history,
					record);
				histories.emplace(history);
			}
			continue;
		}
		// The copy shows the media only if its bytes are kept: what wasn't
		// downloaded must not be downloaded from the copy.
		const auto weak = base::make_weak(this);
		const auto peerId = peer->id;
		const auto id = item->id;
		_storing.emplace(peerId, id);
		storeMedia(peerId, id, media, record.kind, 0, [=](bool kept) {
			if (const auto strong = weak.get()) {
				strong->mediaKnown(peerId, id, 0, kept);
			}
		});
	}
	for (const auto &history : histories) {
		history->checkLocalMessages();
	}
	for (auto &[peer, ids] : erased) {
		passErased(peer, std::move(ids), false);
	}
}

void State::cleared(not_null<History*> history) {
	const auto peer = history->peer->id;
	// What my clearing deletes isn't kept for a minute.
	_cleared[peer] = base::unixtime::now();
	passCleared(history);

	// What is kept stays: clearing takes the copies out of the history,
	// they come back the next time it checks its local messages.
	auto &chat = this->chat(peer);
	chat.restored = false;

	// But the chats list row doesn't go back to them.
	auto hidden = false;
	for (auto &[id, record] : chat.records) {
		if (record.deleted && !(record.flags & RecordFlag::RowHidden)) {
			record.flags |= RecordFlag::RowHidden;
			hidden = true;
		}
	}
	if (hidden) {
		changed(peer);
	}
}

void State::copyRemoved(not_null<const HistoryItem*> item) {
	_copies.remove(item);
}

// The newest deleted message, if it is newer than the last one.
const Record *State::rowRecord(
		PeerId peer,
		MsgId topicRootId,
		HistoryItem *last) {
	const auto i = _chats.find(peer);
	if (i == end(_chats)) {
		return nullptr;
	} else if (!i->second.loaded) {
		load(peer, i->second);
	}
	const auto &records = i->second.records;
	for (auto j = end(records); j != begin(records);) {
		--j;
		const auto &record = j->second;
		if (last && last->isRegular() && record.id <= last->id) {
			return nullptr;
		} else if (!showsNow(peer, record)
			|| (record.flags & RecordFlag::RowHidden)
			|| (topicRootId && record.topicRootId != topicRootId)) {
			continue;
		} else if (last
			&& !last->isRegular()
			&& record.date <= last->date()) {
			return nullptr;
		}
		return &record;
	}
	return nullptr;
}

HistoryItem *State::rowCopy(
		PeerId peer,
		MsgId topicRootId,
		HistoryItem *last) {
	const auto record = rowRecord(peer, topicRootId, last);
	if (!record) {
		return nullptr;
	} else if (const auto copy = findCopy(peer, record->id)) {
		return copy;
	} else if (!_storing.contains(std::make_pair(peer, record->id))
		&& _rowRequests.emplace(peer, topicRootId).second) {
		// Not here: we may be asked while messages are being destroyed.
		crl::on_main(this, [=] {
			createRowCopy(peer, topicRootId);
		});
	}
	return nullptr;
}

void State::createRowCopy(PeerId peer, MsgId topicRootId) {
	_rowRequests.remove(std::make_pair(peer, topicRootId));
	const auto history = _session->data().historyLoaded(peer);
	const auto topic = (history && topicRootId)
		? history->peer->forumTopicFor(topicRootId)
		: nullptr;
	if (!history || (topicRootId && !topic)) {
		return;
	}
	const auto newest = rowRecord(
		peer,
		topicRootId,
		topic ? topic->lastMessage() : history->lastMessage());
	if (!newest) {
		return;
	}
	// The row shows an album whole.
	auto ids = std::vector<MsgId>{ newest->id };
	if (const auto groupedId = newest->groupedId) {
		for (const auto &[id, record] : chat(peer).records) {
			if (showsNow(peer, record)
				&& record.groupedId == groupedId
				&& id != ids.front()) {
				ids.push_back(id);
			}
		}
	}
	auto now = false;
	for (const auto id : ids) {
		const auto &records = chat(peer).records;
		const auto i = records.find(id);
		if (i == end(records)) {
			continue;
		} else if (findCopy(peer, id) || restoreOne(history, i->second)) {
			now = true; // The chat may have been opened meanwhile.
		}
	}
	if (now) {
		if (chat(peer).restored) {
			history->checkLocalMessages();
		}
		refreshRow(history, topicRootId);
	}
}

// Another device had saved it deleted while it was still here, and here it
// has gone without being saved.
void State::originalRemoved(not_null<const HistoryItem*> item) {
	const auto peer = item->history()->peer->id;
	const auto id = item->id;
	const auto i = _chats.find(peer);
	if (!item->isRegular() || i == end(_chats) || !i->second.restored) {
		return;
	}
	const auto &records = i->second.records;
	const auto j = records.find(id);
	if (j == end(records)
		|| !(j->second.flags & RecordFlag::Foreign)
		|| !IsShown(j->second)) {
		return;
	}
	// Not here: the messages are being destroyed.
	crl::on_main(this, [=] {
		const auto history = _session->data().historyLoaded(peer);
		const auto &records = chat(peer).records;
		const auto i = records.find(id);
		if (history
			&& chat(peer).restored
			&& (i != end(records))
			&& showsNow(peer, i->second)
			&& restoreOne(history, i->second)) {
			history->checkLocalMessages();
			refreshRow(history, MsgId());
		}
	});
}

void State::refreshRow(not_null<History*> history, MsgId topicRootId) {
	history->tghubRefreshChatListCopy();
	if (const auto topic = topicRootId
		? history->peer->forumTopicFor(topicRootId)
		: nullptr) {
		topic->tghubRefreshChatListCopy();
	}
}

void State::edited(
		not_null<HistoryItem*> item,
		const HistoryMessageEdition &edition) {
	const auto peer = item->history()->peer;
	if (!item->isRegular()
		|| item->isService()
		|| edition.isEditHide
		|| !Saving::SavesEdits(peer)) {
		return;
	}
	const auto edited = item->Get<HistoryMessageEdited>();
	const auto saved = item->Get<HistoryMessageSavedMediaData>();
	const auto before = (EditedItem && EditedItem->id == item->fullId())
		? EditedItem
		: nullptr;
	const auto &was = before
		? before->text
		: saved
		? saved->text
		: item->originalText();
	const auto wasMedia = before
		? before->media.get()
		: saved
		? saved->media.get()
		: item->media();
	const auto wasEdited = before
		? before->editDate
		: saved
		? saved->tghubEditDate
		: edited
		? edited->date
		: TimeId();
	const auto &now = edition.textWithEntities;
	const auto textChanged = (was.text != now.text)
		|| (was.entities != now.entities);
	const auto mediaChanged = edition.mtpMedia
		&& (MediaId(wasMedia) != MediaId(edition.mtpMedia));
	if (!textChanged && !mediaChanged) {
		return;
	}
	const auto known = record(item);
	if (known && known->deleted && !(known->flags & RecordFlag::Foreign)) {
		return;
	}
	const auto &settings = this->settings();
	const auto formatting = (settings.flags & Saving::Flag::Formatting);
	const auto media = Saving::SavesMedia(peer) ? wasMedia : nullptr;
	noteKind(peer);
	auto &chat = this->chat(peer->id);
	auto &record = chat.records[item->id];
	const auto date = serverDate(item);
	if (!record.deleted) {
		// Otherwise the copy of another device says more.
		record.id = item->id;
		record.date = item->date();
		record.serverDate = (date != record.date) ? date : TimeId();
		record.from = item->from()->id;
		record.flags = (record.flags & kErasedFlags)
			| (item->out() ? RecordFlag::Out : 0)
			| (item->isPost() ? RecordFlag::Post : 0);
		SaveReply(record, item);
		if (const auto signature = item->Get<HistoryMessageSigned>()) {
			record.postAuthor = signature->author;
		}
		record.groupedId = item->groupId().raw();
		record.forward = SaveForward(item);
	}
	// The files of a version go by this time.
	auto replaced = base::unixtime::now();
	while (ranges::contains(record.versions, replaced, &Version::replaced)) {
		++replaced;
	}
	record.changed = replaced;
	auto version = Version{
		.text = PreviousText(was, formatting),
		.date = wasEdited ? wasEdited : date,
		.replaced = replaced,
		.media = SerializeMedia(media),
		.reactions = ((settings.flags & Saving::Flag::Reactions)
			? SaveReactions(item)
			: std::vector<SavedReaction>()),
		.described = DescribedMedia(wasMedia, was),
		.about = AboutMedia(wasMedia),
	};
	version.kind = version.media.isEmpty()
		? UsageKind::Text
		: KindOf(media);
	replaceForeign(peer->id, record, version);
	if (!version.media.isEmpty() && media->webpage()) {
		version.flags |= VersionFlag::VersionOfPreview;
	}
	record.versions.push_back(std::move(version));
	changed(peer->id);
	passSaved([=, peer = peer->id, id = item->id] {
		passVersion(peer, id, replaced);
	});
	if (mediaChanged && media) {
		// A caption edit keeps the media, it is still in the message.
		const auto weak = base::make_weak(this);
		const auto peerId = peer->id;
		const auto id = item->id;
		const auto version = replaced;
		storeMedia(
			peerId,
			id,
			media,
			record.versions.back().kind,
			version,
			[=](bool kept) {
				if (const auto strong = weak.get()) {
					strong->mediaKnown(peerId, id, version, kept);
				}
			});
	}
}

// Another device was quicker to pass the same version.
void State::replaceForeign(
		PeerId peer,
		Record &record,
		Version &version) {
	const auto key = Sync::KeyFrom(peer, record, version);
	const auto i = key
		? ranges::find_if(record.versions, [&](const Version &was) {
			return (was.flags & VersionFlag::VersionForeign)
				&& (Sync::KeyFrom(peer, record, was) == key);
		})
		: end(record.versions);
	if (i == end(record.versions)) {
		return;
	}
	const auto replaced = i->replaced;
	version.flags = i->flags & (quint32(VersionFlag::VersionErased)
		| VersionFlag::VersionMediaErased
		| VersionFlag::VersionMediaHidden);
	if (!i->gone && !(i->flags & VersionFlag::VersionFileGone)) {
		version.file = i->file;
	}
	record.versions.erase(i);
	dropStoredIf(record, [&](const Stored &entry) {
		return (entry.version == replaced);
	});
}

void State::markViewed(not_null<HistoryItem*> item) {
	deleted({ item }, false, true);
	const auto peer = item->history()->peer;
	const auto ids = MTP_vector<MTPint>(1, MTP_int(item->id));
	const auto api = &_session->api();
	if (const auto channel = peer->asChannel()) {
		api->request(MTPchannels_ReadMessageContents(
			channel->inputChannel(),
			ids
		)).send();
	} else {
		api->request(MTPmessages_ReadMessageContents(
			ids
		)).done([=](const MTPmessages_AffectedMessages &result) {
			api->applyAffectedMessages(peer, result);
		}).send();
	}
}

void State::restore(not_null<History*> history) {
	const auto peer = history->peer->id;
	auto &chat = this->chat(peer);
	downloadFirst(peer);
	if (chat.restored) {
		return;
	}
	noteKind(history->peer);
	HideRead::Opened(history);
	chat.restored = true;
	auto now = false;
	for (const auto &[id, record] : chat.records) {
		if (showsNow(peer, record) && restoreOne(history, record)) {
			now = true;
		}
	}
	if (now) {
		history->checkLocalMessages();
	}
}

bool State::restoreOne(not_null<History*> history, const Record &record) {
	const auto peer = history->peer->id;
	const auto id = record.id;
	if (findCopy(peer, id) || _storing.contains(std::make_pair(peer, id))) {
		return false;
	}
	const auto cached = ranges::any_of(record.stored, [](const auto &e) {
		return (e.in != StoredIn::File)
			|| (IsFromSync(e) && e.kind == UsageKind::Photo);
	});
	if (!cached) {
		restoreCopy(history, record);
		return true;
	}
	const auto weak = base::make_weak(this);
	putBack(record, [=] {
		if (const auto strong = weak.get()) {
			strong->restored(peer, id);
		}
	});
	return false;
}

// The bytes go back to the caches before the media asks for them.
void State::putBack(const Record &record, Fn<void()> done) {
	auto entries = std::vector<Stored>();
	for (const auto &stored : record.stored) {
		if (stored.in != StoredIn::File) {
			entries.push_back(stored);
		}
	}
	const auto weak = base::make_weak(this);
	const auto left = std::make_shared<int>(int(entries.size()) + 1);
	const auto one = [=] {
		crl::on_main(weak, [=] {
			if (!--*left) {
				done();
			}
		});
	};
	loadSyncPhotos(record, one);
	for (const auto &stored : entries) {
		const auto key = stored.key;
		const auto big = (stored.in == StoredIn::BigCache);
		media().getWithTag(key, [=](
				Storage::Cache::Database::TaggedValue &&value) {
			if (value.bytes.isEmpty()) {
				one();
				return;
			}
			crl::on_main(weak, [=, value = std::move(value)]() mutable {
				auto &data = _session->data();
				auto &cache = big ? data.cacheBigFile() : data.cache();
				cache.putIfEmpty(
					key,
					std::move(value),
					[=](Storage::Cache::Error) { one(); });
			});
		});
	}
}

void State::registerFiles(PeerId peer, const Record &record) {
	for (const auto &stored : record.stored) {
		if (stored.in == StoredIn::File) {
			_files[DocumentId(stored.key.low)] = { peer, record.id };
		}
	}
}

void State::restoreCopy(
		not_null<History*> history,
		const Record &record,
		bool kept) {
	const auto peer = history->peer->id;
	const auto media = (record.flags & RecordFlag::MediaRemoved)
		? ReadMedia()
		: DeserializeMedia(_session, record.media);
	if (media
		&& !kept
		&& !mediaKept(record, 0, media.photo, media.document)) {
		auto &records = chat(peer).records;
		if (const auto i = records.find(record.id); i != end(records)) {
			mediaLost(i->second, peer, 0);
		}
	}
	registerFiles(peer, record);
	[[maybe_unused]] const auto copy = createCopy(history, record);
}

void State::restored(PeerId peer, MsgId id) {
	const auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records)
		|| !showsNow(peer, i->second)
		|| findCopy(peer, id)) {
		return;
	}
	const auto history = _session->data().history(peer);
	const auto topicRootId = i->second.topicRootId;
	restoreCopy(history, i->second);
	if (chat(peer).restored) {
		// Otherwise it is only for the chats list row, the rest of the
		// copies are created when the chat is opened.
		history->checkLocalMessages();
	}
	refreshRow(history, topicRootId);
}

Storage::Cache::Database &State::media() {
	if (!_media) {
		auto settings = Storage::Cache::Database::Settings();
		settings.clearOnWrongKey = true;
		settings.totalSizeLimit = 0;
		settings.totalTimeLimit = 0;
		settings.maxDataSize = Storage::kMaxFileInMemory;
		_media.emplace(Core::App().databases().get(
			_folder + u"media"_q,
			settings));
		(*_media)->open(_session->local().cacheKey());
	}
	return **_media;
}

bool State::wants(PeerId peer, MsgId id, TimeId version) {
	auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records)) {
		return false;
	} else if (!version) {
		return i->second.deleted
			&& !(i->second.flags & RecordFlag::MediaRemoved);
	}
	const auto &versions = i->second.versions;
	return ranges::any_of(versions, [&](const Version &entry) {
		return (entry.replaced == version) && !entry.mediaRemoved;
	});
}

// The cache first, then the downloaded file of any size. What streaming
// left in the cache of big files is not a whole file: not kept.
void State::storeMedia(
		PeerId peer,
		MsgId id,
		Data::Media *media,
		UsageKind kind,
		TimeId version,
		Fn<void(bool kept)> known) {
	const auto weak = base::make_weak(this);
	const auto document = media ? media->document() : nullptr;
	const auto main = MainKey(media ? media->photo() : nullptr, document);
	if (!main) {
		known(true);
	} else if (!main->valid()) {
		known(false);
	}
	for (const auto &key : CacheKeys(media)) {
		_session->data().cache().getWithTag(key, [=](
				Storage::Cache::Database::TaggedValue &&value) {
			const auto empty = value.bytes.isEmpty();
			crl::on_main(weak, [=, value = std::move(value)]() mutable {
				const auto isMain = main && (key == *main);
				if (!empty) {
					stored(peer, id, {
						.key = key,
						.size = value.bytes.size(),
						.in = StoredIn::Cache,
						.kind = kind,
						.version = version,
					}, std::move(value));
					if (isMain) {
						known(true);
						passSaved([=] {
							passFile(peer, id, version);
						});
					}
				} else if (isMain && document) {
					storeUncached(peer, id, document, kind, version, known);
				} else if (isMain) {
					known(false);
				}
			});
		});
	}
}

void State::storeUncached(
		PeerId peer,
		MsgId id,
		not_null<DocumentData*> document,
		UsageKind kind,
		TimeId version,
		Fn<void(bool kept)> known) {
	const auto file = LocalFile(document);
	if (file.isEmpty()) {
		known(false);
		return;
	}
	known(true);
	storeFile(std::make_shared<FileCopy>(FileCopy{
		.peer = peer,
		.id = id,
		.document = document->id,
		.path = file,
		.size = document->size,
		.kind = kind,
		.version = version,
	}), 0);
}

void State::mediaKnown(PeerId peer, MsgId id, TimeId version, bool kept) {
	if (!version) {
		_storing.remove(std::make_pair(peer, id));
	}
	auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records)) {
		return;
	}
	auto &record = i->second;
	if (version) {
		if (!kept) {
			mediaLost(record, peer, version);
		}
		return;
	} else if (!record.deleted) {
		return;
	} else if (!kept) {
		mediaLost(record, peer, 0);
	}
	if (const auto copy = findCopy(peer, id)) {
		if (!kept) {
			replaceCopy(peer, record);
		}
		return;
	}
	if (!showsNow(peer, record)) {
		return;
	}
	const auto history = _session->data().history(peer);
	const auto topicRootId = record.topicRootId;
	restoreCopy(history, record, kept);
	history->checkLocalMessages();
	refreshRow(history, topicRootId);
}

// What is kept of the media goes, the copy or the version shows that the
// media was removed.
void State::mediaLost(Record &record, PeerId peer, TimeId version) {
	if (version) {
		const auto j = ranges::find(record.versions, version, &Version::replaced);
		if (j == end(record.versions) || j->mediaRemoved) {
			return;
		}
		j->media = QByteArray();
		j->mediaRemoved = true;
	} else if (record.flags & RecordFlag::MediaRemoved) {
		return;
	} else {
		record.media = QByteArray();
		record.flags |= RecordFlag::MediaRemoved;
	}
	dropStoredIf(record, [&](const Stored &entry) {
		return (entry.version == version) && !IsFromSync(entry);
	});
	changed(peer);
}

bool State::mediaKept(
		const Record &record,
		TimeId version,
		PhotoData *photo,
		DocumentData *document) const {
	const auto main = MainKey(photo, document);
	if (!main) {
		return true;
	} else if (!main->valid()) {
		return false;
	}
	auto chunks = int64();
	for (const auto &stored : record.stored) {
		if (stored.in == StoredIn::Cache && stored.key == *main) {
			return true;
		} else if (stored.in == StoredIn::File
			&& document
			&& stored.key.low == uint64(document->id)) {
			chunks += stored.size;
		}
	}
	return document && (document->size > 0) && (chunks == document->size);
}

// A downloaded file of any size goes in chunks, one at a time.
void State::storeFile(std::shared_ptr<FileCopy> copy, int index) {
	if (!wants(copy->peer, copy->id, copy->version)) {
		return;
	} else if (!index) {
		const auto &stored = chat(copy->peer).records[copy->id].stored;
		if (ranges::contains(stored, ChunkKey(copy->document, 0), &Stored::key)) {
			return;
		}
	}
	const auto weak = base::make_weak(this);
	crl::async([=] {
		auto file = QFile(copy->path);
		auto bytes = QByteArray();
		if (file.open(QIODevice::ReadOnly)
			&& file.seek(int64(index) * kFileChunk)) {
			bytes = file.read(kFileChunk);
		}
		crl::on_main(weak, [=, bytes = std::move(bytes)]() mutable {
			const auto expected = std::min(
				kFileChunk,
				copy->size - int64(index) * kFileChunk);
			if (bytes.size() != expected
				|| !wants(copy->peer, copy->id, copy->version)) {
				dropFile(copy);
				return;
			}
			const auto key = ChunkKey(copy->document, index);
			media().put(key, std::move(bytes), [=](Storage::Cache::Error) {
				crl::on_main(weak, [=] {
					chunkStored(copy, index, expected);
				});
			});
		});
	});
}

void State::chunkStored(
		std::shared_ptr<FileCopy> copy,
		int index,
		int64 size) {
	const auto key = ChunkKey(copy->document, index);
	if (!wants(copy->peer, copy->id, copy->version)) {
		release({ Stored{ .key = key } });
		dropFile(copy);
		return;
	}
	auto &record = chat(copy->peer).records[copy->id];
	if (!ranges::contains(record.stored, key, &Stored::key)) {
		record.stored.push_back({
			.key = key,
			.size = size,
			.in = StoredIn::File,
			.kind = copy->kind,
			.version = copy->version,
		});
		changed(copy->peer);
	}
	_files[copy->document] = { copy->peer, copy->id };
	if (int64(index + 1) * kFileChunk < copy->size) {
		storeFile(copy, index + 1);
	} else {
		passFile(copy->peer, copy->id, copy->version);
	}
}

// An unfinished copy of a file is of no use.
void State::dropFile(std::shared_ptr<FileCopy> copy) {
	auto &records = chat(copy->peer).records;
	const auto i = records.find(copy->id);
	if (i == end(records)) {
		return;
	}
	if (dropStoredIf(i->second, [&](const Stored &entry) {
		return (entry.in == StoredIn::File)
			&& (entry.key.low == uint64(copy->document));
	})) {
		changed(copy->peer);
	}
	mediaKnown(copy->peer, copy->id, copy->version, false);
}

void State::stored(
		PeerId peer,
		MsgId id,
		Stored entry,
		Storage::Cache::Database::TaggedValue &&value) {
	if (!wants(peer, id, entry.version)) {
		return;
	}
	auto &record = chat(peer).records[id];
	if (ranges::contains(record.stored, entry.key, &Stored::key)) {
		return;
	}
	record.stored.push_back(entry);
	media().put(entry.key, std::move(value));
	changed(peer);
}

void State::dropStored(Record &record) {
	release(base::take(record.stored));
}

// One file may be kept for several messages, its bytes go with the last.
void State::release(const std::vector<Stored> &entries) {
	if (_indexUnread || _laterUnread) {
		return;
	}
	const auto load = [&](PeerId peer, Chat &chat) {
		this->load(peer, chat);
	};
	for (const auto &entry : entries) {
		if (MayRemoveMedia(_chats, load, entry.key)) {
			media().remove(entry.key);
		}
	}
}

std::unique_ptr<Media::Streaming::Loader> State::fileLoader(
		not_null<const DocumentData*> document) {
	const auto i = _files.find(document->id);
	if (i == end(_files) || document->size <= 0) {
		return nullptr;
	}
	const auto media = document->activeMediaView();
	if ((media && !media->bytes().isEmpty())
		|| !document->location(true).isEmpty()) {
		return nullptr;
	}
	const auto &records = chat(i->second.first).records;
	const auto j = records.find(i->second.second);
	if (j == end(records)) {
		return nullptr;
	}
	auto chunks = std::vector<Storage::Cache::Key>();
	auto size = int64();
	for (const auto &stored : j->second.stored) {
		if (stored.in == StoredIn::File
			&& stored.key.low == uint64(document->id)) {
			chunks.push_back(stored.key);
			size += stored.size;
		}
	}
	if (size != document->size) {
		return nullptr;
	}
	ranges::sort(chunks, ranges::less(), &Storage::Cache::Key::high);
	return std::make_unique<FileLoader>(
		base::make_weak(this),
		std::move(chunks),
		document->size,
		document->bigFileBaseCacheKey());
}

void State::readChunk(
		Storage::Cache::Key key,
		FnMut<void(QByteArray&&)> done) {
	media().get(key, std::move(done));
}

std::vector<ChatUsage> State::usage() {
	auto result = std::vector<ChatUsage>();
	for (auto &[peer, chat] : _chats) {
		if (!chat.loaded) {
			load(peer, chat);
		}
		auto entry = ChatUsage{
			.peer = peer,
			.kind = kindOf(peer, chat).value_or(Saving::Kind::Groups),
		};
		for (const auto &[id, record] : chat.records) {
			for (const auto &stored : record.stored) {
				entry.sizes[int(stored.kind)] += stored.size;
			}
			entry.sizes[int(UsageKind::Text)] += TextSize(record);
		}
		if (entry.total() > 0) {
			result.push_back(entry);
		}
	}
	ranges::sort(result, ranges::greater(), &ChatUsage::total);
	return result;
}

bool State::clearUsage(
		PeerId peer,
		const std::vector<UsageKind> &kinds,
		EraseWhere where) {
	readAgain();
	auto result = !_indexUnread;
	const auto text = ranges::contains(kinds, UsageKind::Text);
	const auto everywhere = _sync && (where == EraseWhere::Everywhere);
	const auto here = _sync && !everywhere;
	auto peers = std::vector<PeerId>();
	for (const auto &[id, chat] : _chats) {
		if (!peer || id == peer) {
			peers.push_back(id);
		}
	}
	const auto cleared = [&](UsageKind kind) {
		return ranges::contains(kinds, kind);
	};
	for (const auto id : peers) {
		auto &chat = this->chat(id);
		if (chat.unread) {
			result = false;
			continue;
		}
		auto forgotten = std::vector<MsgId>();
		auto erased = std::vector<Sync::MsgId>();
		auto versions = std::vector<Sync::VersionKey>();
		for (auto &[msgId, record] : chat.records) {
			if (record.gone
				|| (_sync && (record.flags & RecordFlag::Erased))) {
				continue;
			}
			const auto key = everywhere
				? Sync::KeyFrom(id, record)
				: std::nullopt;
			if (text) {
				forgotten.push_back(msgId);
				if (key && record.deleted) {
					erased.push_back(key->within());
				} else if (key) {
					for (const auto &version : record.versions) {
						if (const auto name = Sync::KeyFrom(
								id,
								record,
								version)) {
							versions.push_back(*name);
						}
					}
				}
				continue;
			}
			auto changed = dropStoredIf(record, [&](const Stored &entry) {
				return cleared(entry.kind);
			});
			for (auto &version : record.versions) {
				const auto has = !version.media.isEmpty() || version.about;
				if (has && cleared(version.kind)) {
					version.media = QByteArray();
					version.mediaRemoved = true;
					version.file = std::nullopt;
					if (here) {
						version.flags |= VersionFlag::VersionMediaHidden;
					}
					changed = true;
				}
			}
			const auto has = !record.media.isEmpty() || record.about;
			if (has && cleared(record.kind)) {
				record.media = QByteArray();
				record.flags |= RecordFlag::MediaRemoved;
				record.file = std::nullopt;
				if (here) {
					record.flags |= RecordFlag::MediaHidden;
				}
				changed = true;
				replaceCopy(id, record);
			}
			if (changed) {
				this->changed(id);
				if (key) {
					erased.push_back(key->within());
				}
			}
		}
		if (everywhere && travels(id)) {
			const auto name = *Sync::PeerFrom(id);
			if (text) {
				passErased(id, std::move(erased), true);
				for (auto &part : Sync::Erasing(name, std::move(versions))) {
					_sync->record(Sync::BodyEraseVersions{ std::move(part) });
				}
			} else {
				for (auto &part : Sync::ErasingMedia(
						name,
						std::move(erased),
						Sync::KindsFrom(kinds),
						uint32(base::unixtime::now()))) {
					_sync->record(Sync::BodyEraseMedia{ std::move(part) });
				}
			}
		}
		for (const auto msgId : forgotten) {
			if (here) {
				hideHere(id, chat.records[msgId]);
			}
			forget(id, msgId);
		}
	}
	return result;
}

void State::replaceCopy(PeerId peer, const Record &record) {
	if (const auto copy = findCopy(peer, record.id)) {
		_copies.remove(copy);
		const auto history = copy->history();
		const auto topicRootId = record.topicRootId;
		copy->destroy();
		restoreCopy(history, record);
		history->checkLocalMessages();
		refreshRow(history, topicRootId);
	}
}

std::vector<const Record*> State::deletedIn(PeerId peer) {
	auto result = std::vector<const Record*>();
	for (const auto &[id, record] : chat(peer).records) {
		if (IsShown(record)) {
			result.push_back(&record);
		}
	}
	return result;
}

bool State::clearDeleted(PeerId peer, EraseWhere where) {
	readAgain();
	const auto everywhere = _sync && (where == EraseWhere::Everywhere);
	if (chat(peer).unread) {
		return false;
	}
	auto forgotten = std::vector<MsgId>();
	auto erased = std::vector<Sync::MsgId>();
	for (const auto &[id, record] : chat(peer).records) {
		if (!IsShown(record)) {
			continue;
		}
		forgotten.push_back(id);
		if (everywhere) {
			if (const auto key = Sync::KeyFrom(peer, record)) {
				erased.push_back(key->within());
			}
		}
	}
	if (everywhere) {
		passErased(peer, std::move(erased), true);
	}
	for (const auto id : forgotten) {
		if (_sync && !everywhere) {
			hideHere(peer, chat(peer).records[id]);
		}
		forget(peer, id);
	}
	return true;
}

const Copy *State::copy(not_null<const HistoryItem*> item) const {
	const auto i = _copies.find(item);
	return (i != end(_copies)) ? &i->second : nullptr;
}

const Record *State::record(not_null<const HistoryItem*> item) {
	const auto copy = this->copy(item);
	const auto peer = copy ? copy->peer : item->history()->peer->id;
	const auto id = copy ? copy->original : item->id;
	if (!copy && !item->isRegular()) {
		return nullptr;
	}
	const auto i = _chats.find(peer);
	if (i == end(_chats) || (!i->second.file && !i->second.loaded)) {
		return nullptr;
	}
	const auto &records = chat(peer).records;
	const auto j = records.find(id);
	return (j != end(records)) ? &j->second : nullptr;
}

void State::removeVersion(
		not_null<const HistoryItem*> item,
		TimeId replaced,
		EraseWhere where) {
	const auto copy = this->copy(item);
	const auto peer = copy ? copy->peer : item->history()->peer->id;
	const auto id = copy ? copy->original : item->id;
	auto &chat = this->chat(peer);
	const auto i = chat.records.find(id);
	if (i == end(chat.records)) {
		return;
	}
	const auto &record = i->second;
	const auto j = ranges::find(
		record.versions,
		replaced,
		&Version::replaced);
	if (j == end(record.versions)) {
		return;
	} else if (const auto key = (_sync && travels(peer))
		? Sync::KeyFrom(peer, record, *j)
		: std::nullopt) {
		if (where == EraseWhere::Everywhere) {
			for (auto &part : Sync::Erasing(key->message.peer, { *key })) {
				_sync->record(Sync::BodyEraseVersions{ std::move(part) });
			}
		} else {
			chat.hidden.emplace(Hidden{
				.id = id,
				.date = record.givenDate(),
				.version = TimeId(key->date),
				.text = key->text,
			});
		}
	}
	eraseVersion(peer, id, replaced);
}

void State::eraseVersion(PeerId peer, MsgId id, TimeId replaced) {
	auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records)) {
		return;
	}
	auto &record = i->second;
	record.versions.erase(
		ranges::remove(record.versions, replaced, &Version::replaced),
		end(record.versions));
	if (record.versions.empty() && !record.deleted) {
		dropStored(record);
		records.erase(i);
	} else {
		dropStoredIf(record, [&](const Stored &entry) {
			return (entry.version == replaced);
		});
	}
	changed(peer);
}

namespace {

void ShowVersions(
	std::shared_ptr<ChatHelpers::Show> show,
	not_null<const HistoryItem*> item);

void ShowDeleted(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

void ConfirmClearDeleted(
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session,
		PeerId peer,
		Fn<void()> done) {
	ConfirmErase(
		show,
		session,
		Value(Phrase::ClearDeletedSure),
		tr::lng_box_delete(),
		[=](bool everywhere) {
			const auto state = Lookup(session);
			if (state && !state->clearDeleted(peer, everywhere
					? EraseWhere::Everywhere
					: EraseWhere::Here)) {
				show->showToast(Text(Phrase::SavedUnread));
			}
			if (done) {
				done();
			}
		});
}

// "Icons instead of labels" (as AyuGram Desktop): a pencil for edited in
// every chat, a wastebasket for deleted. Without them the labels of the
// settings. Burnt self-destructing media always has the fire.
[[nodiscard]] bool UsesIcons(const Saving::Settings &settings) {
	return (settings.flags & Saving::Flag::Icons) != 0;
}

[[nodiscard]] QString EditedIcon() {
	return QString::fromUtf8("\xE2\x9C\x8F\xEF\xB8\x8F"); // Pencil.
}

[[nodiscard]] QString BurnedIcon() {
	return QString::fromUtf8("\xF0\x9F\x94\xA5"); // Fire.
}

// The kept messages of an album stay in it with the live ones.
[[nodiscard]] bool HasInAlbum(
		not_null<const State*> state,
		not_null<const HistoryItem*> item,
		bool copy) {
	const auto group = item->history()->owner().groups().find(item);
	return group && ranges::any_of(group->items, [&](const auto &part) {
		return (state->copy(part) != nullptr) == copy;
	});
}

[[nodiscard]] QString DeletedLabel(const Saving::Settings &settings) {
	return UsesIcons(settings)
		? QString::fromUtf8("\xF0\x9F\x97\x91\xEF\xB8\x8F") // Wastebasket.
		: settings.deletedLabel;
}

[[nodiscard]] QString EditedLabel(const Saving::Settings &settings) {
	return UsesIcons(settings)
		? EditedIcon()
		: settings.editedLabel.isEmpty()
		? tr::lng_edited(tr::now)
		: settings.editedLabel;
}

} // namespace

State *Lookup(not_null<Main::Session*> session) {
	auto &states = States();
	const auto i = states.find(session);
	return (i != end(states)) ? i->second.get() : nullptr;
}

State *Lookup(not_null<const HistoryItem*> item) {
	return Lookup(&item->history()->session());
}

ReadMedia DeserializeMedia(
		not_null<Main::Session*> session,
		const QByteArray &media) {
	if (media.isEmpty()) {
		return {};
	}
	auto stream = QDataStream(media);
	auto kind = quint32();
	stream >> kind;
	if (MediaKind(kind) == MediaKind::Photo) {
		auto id = quint64();
		auto access = quint64();
		auto fileReference = QByteArray();
		auto date = qint32();
		auto dc = qint32();
		auto inlineThumbnail = QByteArray();
		stream >> id >> access >> fileReference >> date >> dc
			>> inlineThumbnail;
		auto sizes = std::array<ImageWithLocation, 3>();
		for (auto &size : sizes) {
			auto location = QByteArray();
			auto bytes = qint32();
			stream >> location >> bytes;
			if (const auto read = ImageLocation::FromSerialized(location)) {
				size.location = *read;
			}
			size.bytesCount = bytes;
		}
		if (stream.status() != QDataStream::Ok || !id) {
			return {};
		}
		return { .photo = session->data().photo(
			id,
			access,
			fileReference,
			date,
			dc,
			false,
			inlineThumbnail,
			sizes[0],
			sizes[1],
			sizes[2],
			ImageWithLocation(),
			ImageWithLocation(),
			crl::time(0)).get() };
	} else if (MediaKind(kind) == MediaKind::Document) {
		const auto document = Serialize::Document::readFromStream(
			session,
			AppVersion,
			stream);
		return { .document = document };
	}
	return {};
}

UsageKind KindOf(Data::Media *media) {
	const auto document = media ? media->document() : nullptr;
	if (media && media->photo()) {
		return UsageKind::Photo;
	} else if (!document) {
		return UsageKind::Text;
	} else if (document->isVoiceMessage() || document->isVideoMessage()) {
		return UsageKind::Voice;
	} else if (document->isAnimation()) {
		return UsageKind::Gif;
	} else if (document->isVideoFile()) {
		return UsageKind::Video;
	} else if (document->isAudioFile()) {
		return UsageKind::Music;
	}
	return UsageKind::File;
}

std::optional<Storage::Cache::Key> MainKey(
		PhotoData *photo,
		DocumentData *document) {
	if (photo) {
		return photo->location(Data::PhotoSize::Large).file().cacheKey();
	} else if (document && !document->sticker()) {
		return document->cacheKey();
	}
	return std::nullopt;
}

Storage::Cache::Key ChunkKey(DocumentId document, int index) {
	return { kChunkTag | uint64(index), uint64(document) };
}

void Start(not_null<Main::Session*> session) {
	States().emplace(session, std::make_unique<State>(session));
	session->lifetime().add([=] {
		States().remove(session);
	});
}

void EraseStorage(not_null<Main::Account*> account) {
	ScheduleRemoveFolder(Folder(account));
}

void EraseDomainStorage(
		not_null<Main::Domain*> domain,
		const QString &dataName) {
	for (auto i = 0; i != Main::Domain::kPremiumMaxAccounts; ++i) {
		auto account = Main::Account(domain, dataName, i);
		EraseStorage(&account);
	}
}

void Deleted(const std::vector<not_null<HistoryItem*>> &items) {
	if (items.empty()) {
		return;
	} else if (const auto state = Lookup(items.front())) {
		state->deleted(items, false);
	}
}

void DeletedByMe(const std::vector<not_null<HistoryItem*>> &items) {
	if (items.empty()) {
		return;
	} else if (const auto state = Lookup(items.front())) {
		state->deleted(items, true);
	}
}

bool CanKeepForMe(
		not_null<Main::Session*> session,
		const std::vector<FullMsgId> &ids) {
	const auto state = Lookup(session);
	if (!state || ids.empty()) {
		return false;
	}
	for (const auto &id : ids) {
		const auto item = session->data().message(id);
		if (!item
			|| !item->isRegular()
			|| item->isService()
			|| !Saving::KeepsForMe(item->history()->peer)) {
			return false;
		}
	}
	return true;
}

BeforeEdit::BeforeEdit(HistoryItem *item) {
	const auto saved = item
		? item->Get<HistoryMessageSavedMediaData>()
		: nullptr;
	if (saved) {
		_data = std::make_unique<Was>(Was{
			.id = item->fullId(),
			.text = saved->text,
			.media = saved->media ? saved->media->clone(item) : nullptr,
			.editDate = saved->tghubEditDate,
		});
		EditedItem = _data.get();
	}
}

BeforeEdit::~BeforeEdit() {
	if (_data) {
		EditedItem = nullptr;
	}
}

KeepForMe::KeepForMe(bool keep) : _was(KeepingForMe) {
	KeepingForMe = keep;
}

KeepForMe::~KeepForMe() {
	KeepingForMe = _was;
}

bool CanEraseEverywhere(
		not_null<Main::Session*> session,
		const std::vector<FullMsgId> &ids) {
	const auto state = Lookup(session);
	return state && state->synced() && ranges::any_of(ids, [&](FullMsgId id) {
		const auto item = session->data().message(id);
		return item && state->copy(item);
	});
}

EraseEverywhere::EraseEverywhere(bool everywhere) : _was(ErasingEverywhere) {
	ErasingEverywhere = everywhere;
}

EraseEverywhere::~EraseEverywhere() {
	ErasingEverywhere = _was;
}

void SentWithDate(not_null<const HistoryItem*> item, TimeId date) {
	if (const auto state = Lookup(item)) {
		state->sentWithDate(item, date);
	}
}

bool IsProtectedCopy(not_null<const HistoryItem*> item) {
	const auto state = Lookup(item);
	const auto record = (state && state->copy(item))
		? state->record(item)
		: nullptr;
	if (!record) {
		return false;
	} else if (record->flags & RecordFlag::NoForwards) {
		return true;
	}
	const auto peer = item->history()->peer;
	return (record->flags & RecordFlag::ForwardsUnknown)
		&& (!peer->isLoaded() || !peer->allowsForwarding());
}

bool FromSync(not_null<const DocumentData*> document) {
	const auto state = Lookup(&document->session());
	return state && state->fromSync(document);
}

void Left(not_null<History*> history) {
	if (const auto state = Lookup(&history->session())) {
		state->passCleared(history);
	}
}

void Cleared(not_null<History*> history) {
	if (const auto state = Lookup(&history->session())) {
		state->cleared(history);
	}
}

void Edited(
		not_null<HistoryItem*> item,
		const HistoryMessageEdition &edition) {
	if (const auto state = Lookup(item)) {
		state->edited(item, edition);
	}
}

void Restore(not_null<History*> history) {
	if (const auto state = Lookup(&history->session())) {
		state->restore(history);
	}
}

bool IsCopy(not_null<const HistoryItem*> item) {
	const auto state = Lookup(item);
	return state && state->copy(item);
}

MsgId CopyOriginalId(not_null<const HistoryItem*> item) {
	const auto state = Lookup(item);
	const auto copy = state ? state->copy(item) : nullptr;
	return copy ? copy->original : MsgId();
}

void CopyRemoved(not_null<const HistoryItem*> item) {
	if (const auto state = Lookup(item)) {
		state->copyRemoved(item);
	}
}

HistoryItem *ChatListCopy(not_null<const History*> history) {
	const auto state = Lookup(&history->session());
	return (state && !history->peer->migrateTo())
		? state->rowCopy(history->peer->id, MsgId(), history->lastMessage())
		: nullptr;
}

HistoryItem *ChatListCopy(not_null<const Data::ForumTopic*> topic) {
	const auto state = Lookup(&topic->session());
	return state
		? state->rowCopy(
			topic->peer()->id,
			topic->rootId(),
			topic->lastMessage())
		: nullptr;
}

QString DateLabel(not_null<const HistoryItem*> item, bool edited) {
	const auto state = Lookup(item);
	if (!state) {
		return QString();
	}
	const auto &settings = state->settings();
	const auto editedLabel = EditedLabel(settings);
	const auto burnedLabel = BurnedIcon();
	auto result = QStringList();
	if (!state->copy(item)) {
		const auto burned = HoldsSelfDestruct(item)
			&& !item->isUnreadMedia();
		const auto deletedPart = HasInAlbum(state, item, true)
			? DeletedLabel(settings)
			: QString();
		// Telegram's own "edited" stays unless it is changed or joined.
		if (edited
			&& (UsesIcons(settings)
				|| !settings.editedLabel.isEmpty()
				|| burned
				|| !deletedPart.isEmpty())) {
			result.push_back(editedLabel);
		}
		if (burned) {
			result.push_back(burnedLabel);
		}
		if (!deletedPart.isEmpty()) {
			result.push_back(deletedPart);
		}
		return result.join(QChar(' '));
	}
	const auto record = state->record(item);
	if (record && HasShownVersions(*record)) {
		edited = true;
	}
	if (edited) {
		result.push_back(editedLabel);
	}
	if (record && (record->flags & RecordFlag::Burned)) {
		result.push_back(burnedLabel);
	}
	if (const auto deleted = DeletedLabel(settings)
		; !deleted.isEmpty() && (!record || WasDeleted(*record))) {
		result.push_back(deleted);
	}
	return result.join(QChar(' '));
}

TranslucentScope::TranslucentScope(
		QPainter &p,
		not_null<const HistoryItem*> item,
		bool albumPart) {
	const auto state = Lookup(item);
	if (state
		&& (state->settings().flags & Saving::Flag::Translucent)
		&& state->copy(item)
		&& (HasInAlbum(state, item, false) == albumPart)) {
		_painter = &p;
		_was = p.opacity();
		p.setOpacity(_was * kTranslucentOpacity);
	}
}

TranslucentScope::~TranslucentScope() {
	if (_painter) {
		_painter->setOpacity(_was);
	}
}

bool HoldsSelfDestruct(not_null<const HistoryItem*> item) {
	const auto media = item->media();
	if (!media
		|| !media->ttlSeconds()
		|| !item->isRegular()
		|| item->out()
		|| !Saving::SavesDeleted(item->history()->peer)) {
		return false;
	}
	const auto state = Lookup(item);
	const auto record = state ? state->record(item) : nullptr;
	return state
		&& !(record
			&& record->deleted
			&& !(record->flags & RecordFlag::Foreign));
}

rpl::producer<TextWithEntities> SelfDestructHint(bool video) {
	return Value(video
		? Phrase::SelfDestructVideoHint
		: Phrase::SelfDestructPhotoHint) | rpl::map(tr::rich);
}

void AddMessageActions(
		not_null<Ui::PopupMenu*> menu,
		HistoryItem *item,
		std::shared_ptr<ChatHelpers::Show> show) {
	const auto state = item ? Lookup(item) : nullptr;
	if (!state) {
		return;
	}
	const auto id = item->fullId();
	const auto session = &item->history()->session();
	const auto record = state->record(item);
	if (record
		&& HasShownVersions(*record)
		&& Interface::Has(Interface::Option::MenuEditHistory)) {
		menu->addAction(Text(Phrase::EditHistory), [=] {
			if (const auto item = session->data().message(id)) {
				ShowVersions(show, item);
			}
		}, &st::menuIconRestore);
	}
	// Another device may have told the sender already.
	const auto told = record
		&& (record->flags & RecordFlag::Burned)
		&& !(record->flags
			& (RecordFlag::BurnedUnsent | RecordFlag::BurnedOpened));
	if (HoldsSelfDestruct(item) && !item->isUnreadMedia() && !told) {
		menu->addAction(Text(Phrase::MarkViewed), [=] {
			const auto item = session->data().message(id);
			const auto state = Lookup(session);
			if (item && state && HoldsSelfDestruct(item)) {
				state->markViewed(item);
			}
		}, &st::menuIconShowInChat);
	}
}

std::unique_ptr<Media::Streaming::Loader> SavedFileLoader(
		not_null<const DocumentData*> document) {
	const auto state = Lookup(&document->session());
	return state ? state->fileLoader(document) : nullptr;
}

void AddChatActions(
		const Ui::Menu::MenuCallback &addAction,
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	const auto state = Lookup(&peer->session());
	const auto deleted = state && !state->deletedIn(peer->id).empty();
	if (!deleted && peer->isSelf()) {
		return;
	}
	const auto session = &peer->session();
	const auto peerId = peer->id;
	addAction(Ui::Menu::MenuCallback::Args{
		.text = u"TGHub"_q,
		.handler = nullptr,
		.icon = &st::menuIconStealth,
		.fillSubmenu = [&](not_null<Ui::PopupMenu*> menu) {
			if (deleted) {
				menu->addAction(Text(Phrase::DeletedMessages), [=] {
					ShowDeleted(controller, peer);
				}, &st::menuIconArchive);
			}
			Exceptions::FillMenu(menu, peer);
			if (!deleted) {
				return;
			}
			const auto show = controller->uiShow();
			menu->addAction(Text(Phrase::ClearDeleted), [=] {
				ConfirmClearDeleted(show, session, peerId, nullptr);
			}, &st::menuIconDelete);
		},
	});
}

std::vector<ChatUsage> CollectUsage(not_null<Main::Session*> session) {
	const auto state = Lookup(session);
	return state ? state->usage() : std::vector<ChatUsage>();
}

bool ClearUsage(
		not_null<Main::Session*> session,
		PeerId peer,
		const std::vector<UsageKind> &kinds,
		bool everywhere) {
	const auto state = Lookup(session);
	return !state || state->clearUsage(
		peer,
		kinds,
		everywhere ? EraseWhere::Everywhere : EraseWhere::Here);
}

void ConfirmErase(
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session,
		rpl::producer<QString> text,
		rpl::producer<QString> confirm,
		Fn<void(bool everywhere)> erase) {
	const auto state = Lookup(session);
	if (!state || !state->synced()) {
		show->show(Ui::MakeConfirmBox({
			.text = std::move(text),
			.confirmed = [=](Fn<void()> close) {
				erase(false);
				close();
			},
			.confirmText = std::move(confirm),
			.confirmStyle = &st::attentionBoxButton,
		}));
		return;
	}
	show->show(Box([
		=,
		text = std::move(text)
	](not_null<Ui::GenericBox*> box) mutable {
		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				std::move(text),
				st::boxLabel),
			st::boxPadding);
		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				Value(SyncPhrase::EraseWhereAbout),
				st::boxDividerLabel),
			style::margins(
				st::boxRowPadding.left(),
				0,
				st::boxRowPadding.right(),
				0));
		box->setWidth(st::boxWideWidth);
		Ui::AddSkip(box->verticalLayout());

		// Three buttons in a row don't fit.
		const auto add = [&](SyncPhrase phrase, bool everywhere) {
			::Settings::AddButtonWithIcon(
				box->verticalLayout(),
				Value(phrase),
				st::settingsAttentionButton
			)->setClickedCallback([=] {
				const auto weak = base::make_weak(box);
				erase(everywhere);
				if (weak) {
					box->closeBox();
				}
			});
		};
		add(SyncPhrase::EraseHere, false);
		add(SyncPhrase::EraseEverywhere, true);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

namespace {

[[nodiscard]] Phrase KindPhrase(UsageKind kind) {
	switch (kind) {
	case UsageKind::Photo: return Phrase::UsagePhotos;
	case UsageKind::Video: return Phrase::UsageVideos;
	case UsageKind::File: return Phrase::UsageFiles;
	case UsageKind::Voice: return Phrase::UsageVoice;
	case UsageKind::Music: return Phrase::UsageMusic;
	case UsageKind::Gif: return Phrase::UsageGifs;
	case UsageKind::Text: return Phrase::UsageText;
	}
	Unexpected("Kind in KindPhrase.");
}

void ShowDeleted(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	const auto session = &peer->session();
	const auto peerId = peer->id;
	const auto weak = base::make_weak(controller);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(Value(Phrase::DeletedMessages));
		box->setWidth(st::boxWideWidth);
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Value(Phrase::Search)));
		const auto list = box->addRow(
			object_ptr<Ui::VerticalLayout>(box),
			style::margins());
		const auto fill = [=] {
			list->clear();
			const auto state = Lookup(session);
			if (!state) {
				return;
			}
			struct Entry {
				MsgId id = 0;
				TimeId date = 0;
				QString author;
				TextWithEntities text;
			};
			const auto query = field->getLastText().trimmed().toLower();
			auto entries = std::vector<Entry>();
			for (const auto record : state->deletedIn(peerId)) {
				auto entry = Entry{
					.id = record->id,
					.date = record->date,
					.author = session->data().peer(record->from)->name(),
					.text = ShownText(record->described, record->text),
				};
				if (entry.text.text.isEmpty()
					&& record->kind != UsageKind::Text) {
					entry.text = { Text(KindPhrase(record->kind)) };
				}
				if (!query.isEmpty()
					&& !entry.text.text.toLower().contains(query)
					&& !entry.author.toLower().contains(query)) {
					continue;
				}
				entries.push_back(std::move(entry));
			}
			ranges::sort(entries, ranges::greater(), &Entry::id);
			if (int(entries.size()) > kDeletedListLimit) {
				entries.resize(kDeletedListLimit);
			}
			if (entries.empty()) {
				list->add(
					object_ptr<Ui::FlatLabel>(
						list,
						Value(Phrase::NoDeleted),
						st::boxDividerLabel),
					st::boxRowPadding);
			}
			for (const auto &entry : entries) {
				Ui::AddSubsectionTitle(
					list,
					rpl::single(entry.author
						+ u", "_q
						+ langDateTimeFull(
							base::unixtime::parse(entry.date))));
				const auto label = list->add(
					object_ptr<Ui::FlatLabel>(
						list,
						rpl::single(entry.text),
						st::boxLabel),
					st::boxRowPadding);
				label->setSelectable(true);
				const auto go = list->add(
					object_ptr<Ui::LinkButton>(
						list,
						tr::lng_context_to_msg(tr::now)),
					st::boxRowPadding);
				const auto id = entry.id;
				go->setClickedCallback([=] {
					const auto state = Lookup(session);
					const auto copy = state
						? state->findCopy(peerId, id)
						: nullptr;
					const auto strong = weak.get();
					if (!strong) {
						return;
					}
					box->closeBox();
					strong->showPeerHistory(
						peerId,
						Window::SectionShow::Way::Forward,
						copy ? copy->id : id);
				});
				Ui::AddSkip(list);
			}
			list->resizeToWidth(list->width());
		};
		fill();
		field->changes() | rpl::on_next(fill, field->lifetime());
		box->setFocusCallback([=] {
			field->setFocusFast();
		});
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		box->addLeftButton(Value(Phrase::ClearDeleted), [=] {
			const auto weakBox = QPointer<Ui::GenericBox>(box.get());
			ConfirmClearDeleted(box->uiShow(), session, peerId, [=] {
				if (weakBox) {
					weakBox->closeBox();
				}
			});
		});
	}));
}

class VersionsDelegate final : public HistoryView::SimpleElementDelegate {
public:
	VersionsDelegate(
		not_null<Window::SessionController*> controller,
		Fn<void()> update)
	: SimpleElementDelegate(controller, std::move(update))
	, _style(std::make_unique<Ui::ChatStyle>(
		controller->session().colorIndicesValue())) {
		_style->apply(controller->defaultChatTheme().get());
	}

	HistoryView::Context elementContext() override {
		return HistoryView::Context::ContactPreview;
	}

	[[nodiscard]] not_null<const Ui::ChatStyle*> style() const {
		return _style.get();
	}

private:
	const std::unique_ptr<Ui::ChatStyle> _style;

};

// A version as a message bubble: its text, media and reactions.
void AddBubble(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller,
		not_null<VersionsDelegate*> delegate,
		not_null<HistoryItem*> item) {
	const auto widget = container->add(object_ptr<Ui::RpWidget>(container));
	const auto owned = widget->lifetime().make_state<AdminLog::OwnedItem>(
		delegate,
		item);
	const auto view = owned->get();
	const auto padding = st::boxRowPadding.left() / 2;
	widget->widthValue(
	) | rpl::filter(
		rpl::mappers::_1 >= (st::historyMinimalWidth / 2)
	) | rpl::on_next([=](int width) {
		const auto height = view->resizeGetHeight(width);
		widget->resize(
			width,
			view->marginTop() + height + view->marginBottom() + padding);
	}, widget->lifetime());

	widget->paintRequest(
	) | rpl::on_next([=](QRect clip) {
		const auto theme = controller->defaultChatTheme().get();
		Window::SectionWidget::PaintBackground(
			controller,
			theme,
			widget,
			clip);
		auto p = QPainter(widget);
		auto context = theme->preparePaintContext(
			delegate->style(),
			widget->rect(),
			widget->rect(),
			widget->rect(),
			controller->isGifPausedAtLeastFor(
				Window::GifPauseReason::Layer));
		p.translate(0, padding / 2);
		context.outbg = view->hasOutLayout();
		view->draw(p, context);
	}, widget->lifetime());

	widget->setMouseTracking(true);
	const auto link = [=](QPoint point) {
		return view->textState(
			point - QPoint(0, padding / 2),
			HistoryView::StateRequest()).link;
	};
	widget->events(
	) | rpl::on_next([=](not_null<QEvent*> e) {
		const auto type = e->type();
		if (type == QEvent::MouseMove) {
			const auto mouse = static_cast<QMouseEvent*>(e.get());
			widget->setCursor(link(mouse->pos())
				? style::cur_pointer
				: style::cur_default);
		} else if (type == QEvent::MouseButtonRelease) {
			const auto mouse = static_cast<QMouseEvent*>(e.get());
			if (const auto handler = link(mouse->pos())) {
				ActivateClickHandler(widget, handler, ClickContext{
					.button = mouse->button(),
					.other = QVariant::fromValue(ClickHandlerContext{
						.itemId = view->data()->fullId(),
						.sessionWindow = base::make_weak(controller),
					}),
				});
			}
		}
	}, widget->lifetime());
}

void ShowVersions(
		std::shared_ptr<ChatHelpers::Show> show,
		not_null<const HistoryItem*> item) {
	const auto session = &item->history()->session();
	const auto controller = show->resolveWindow();
	const auto state = Lookup(session);
	const auto found = state ? state->record(item) : nullptr;
	if (!controller || !found) {
		return;
	}
	const auto id = item->fullId();
	const auto copied = state->copy(item);
	const auto peerId = copied ? copied->peer : item->history()->peer->id;
	const auto record = std::make_shared<Record>(*found);
	const auto weak = base::make_weak(controller);

	// Media of the versions goes back to the cache first.
	state->putBack(*record, [=] {
		const auto controller = weak.get();
		const auto item = session->data().message(id);
		if (!controller || !item) {
			return;
		}
		show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
			box->setTitle(Value(Phrase::EditHistory));
			box->setWidth(st::boxWideWidth);
			const auto content = box->verticalLayout();
			const auto history = item->history();
			const auto delegate = box->lifetime().make_state<
				VersionsDelegate>(controller, [=] {
					box->update();
				});
			// A version shows when an edit replaced it, as this app got it
			// (as AyuGram), the current one is marked so.
			const auto addVersion = [&](
					TextWithEntities text,
					TimeId date,
					const ShownMedia &media,
					const std::vector<SavedReaction> *reactions,
					TimeId replaced,
					bool current = false) {
				const auto when = langDateTimeFull(
					base::unixtime::parse(date));
				Ui::AddSubsectionTitle(
					content,
					rpl::single(!current
						? when
						: (Text(Phrase::CurrentVersion)
							+ QString::fromUtf8(" \xC2\xB7 ")
							+ when)));
				const auto copied = text;
				const auto made = MakeItem(history, {
					.id = history->nextNonHistoryEntryId(),
					.localFlags = MessageFlag::FakeHistoryItem,
					.record = record.get(),
					.date = date,
					.text = WithInstead(
						std::move(text),
						media.instead,
						Sync::DownloadLink(peerId, record->id, replaced)),
					.photo = media.media.photo,
					.document = media.media.document,
					.reactions = reactions,
					.from = item->from()->id,
					.spoiler = media.spoiler,
				});
				AddBubble(content, controller, delegate, made);
				const auto buttons = content->add(
					object_ptr<Ui::VerticalLayout>(content),
					st::boxRowPadding);
				const auto copy = buttons->add(object_ptr<Ui::LinkButton>(
					buttons,
					tr::lng_context_copy_text(tr::now)));
				copy->setClickedCallback([=] {
					TextUtilities::SetClipboardText(TextForMimeData::Rich(
						base::duplicate(copied)));
					show->showToast(tr::lng_text_copied(tr::now));
				});
				if (!current) {
					const auto remove = buttons->add(
						object_ptr<Ui::LinkButton>(
							buttons,
							tr::lng_context_delete_msg(tr::now)));
					remove->setClickedCallback([=] {
						const auto weakBox = base::make_weak(box);
						const auto erase = [=](bool everywhere) {
							const auto item = session->data().message(id);
							const auto state = Lookup(session);
							if (item && state) {
								state->removeVersion(item, replaced, everywhere
									? EraseWhere::Everywhere
									: EraseWhere::Here);
							}
							if (const auto strong = weakBox.get()) {
								strong->closeBox();
							}
						};
						const auto state = Lookup(session);
						if (state && state->synced()) {
							ConfirmErase(
								show,
								session,
								Value(SyncPhrase::EraseVersionSure),
								tr::lng_box_delete(),
								erase);
						} else {
							erase(false);
						}
					});
				}
				Ui::AddSkip(content);
			};
			const auto &versions = record->versions;
			for (auto i = 0; i != int(versions.size()); ++i) {
				const auto &version = versions[i];
				const auto alive = Lookup(session);
				if (!alive || !IsShown(version)) {
					continue;
				}
				addVersion(
					ShownText(version.described, version.text),
					version.replaced ? version.replaced : version.date,
					alive->shownMedia(*record, version),
					&version.reactions,
					version.replaced);
			}
			const auto edited = item->Get<HistoryMessageEdited>();
			const auto media = item->media();
			const auto now = SaveReactions(item);
			addVersion(
				item->originalText(),
				(!versions.empty() && versions.back().replaced)
					? versions.back().replaced
					: edited
					? edited->date
					: item->date(),
				ShownMedia{ .media = {
					.photo = media ? media->photo() : nullptr,
					.document = media ? media->document() : nullptr,
				} },
				&now,
				0,
				true);
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		}));
	});
}

} // namespace
} // namespace TGHub::MessageHistory
