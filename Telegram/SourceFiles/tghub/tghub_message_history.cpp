/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_message_history.h"

#include "base/timer.h"
#include "base/weak_ptr.h"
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
#include "media/streaming/media_streaming_loader.h"
#include "data/data_document_media.h"
#include "storage/details/storage_file_utilities.h"
#include "storage/file_download.h"
#include "storage/storage_databases.h"
#include "storage/storage_encryption.h"
#include "storage/serialize_document.h"
#include "storage/storage_account.h"
#include "tghub/tghub_archive_files.h"
#include "tghub/tghub_exceptions.h"
#include "tghub/tghub_interface.h"
#include "tghub/tghub_lang.h"
#include "tghub/tghub_saving.h"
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

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtGui/QGuiApplication>
#include <QtGui/QClipboard>

namespace TGHub::MessageHistory {

using namespace Storage::details;

namespace {

const auto kIndexName = u"index"_q;
constexpr auto kIndexVersion = quint32(2);
constexpr auto kChatVersion = quint32(4);
constexpr auto kRecordSizeHint = 256;
constexpr auto kSaveDelay = crl::time(1000);
constexpr auto kSaveRetryDelay = crl::time(10 * 1000);
constexpr auto kReadRetryFirst = crl::time(10 * 1000);
constexpr auto kReadRetryLast = crl::time(10 * 60 * 1000);
constexpr auto kTranslucentOpacity = 0.5;
constexpr auto kCleanupDelay = crl::time(10 * 1000);
constexpr auto kCleanupPeriod = crl::time(24 * 60 * 60 * 1000);
// Clearing the history on the server comes back as a channel update.
constexpr auto kClearedSuppress = TimeId(60);
constexpr auto kDeletedListLimit = 200;
constexpr auto kFileChunk = int64(64) * Media::Streaming::Loader::kPartSize;
constexpr auto kChunkTag = uint64(0x5447480000000000ULL);

enum class MediaKind : quint32 {
	None,
	Photo,
	Document,
};

enum RecordFlag : quint32 {
	Out = (1U << 0),
	Post = (1U << 1),
	// Self-destructing media I opened, or out of time, but kept. The same on
	// all platforms (docs/spec/message-history.md). Without the two flags
	// below the copy was made by "Mark as viewed": the sender was told and
	// the message wasn't deleted. So were all burned ones of older versions.
	Burned = (1U << 2),
	MediaRemoved = (1U << 3),
	// I cleared the chat after that: not shown in its chats list row.
	RowHidden = (1U << 4),
	// Burned: opened, the sender wasn't told from here, then deleted.
	BurnedUnsent = (1U << 5),
	// Burned: marked as viewed, then deleted.
	BurnedRemoved = (1U << 6),
};

// Where the bytes go back to: the cache, the cache of streamed files, or
// nowhere, read on demand as chunks of a downloaded file.
enum class StoredIn : quint32 {
	Cache,
	BigCache,
	File,
};

struct Stored {
	Storage::Cache::Key key;
	int64 size = 0;
	StoredIn in = StoredIn::Cache;
	UsageKind kind = UsageKind::Text;
	TimeId version = 0; // Version::replaced, zero for the message itself.
};

struct SavedReaction {
	QString emoji;
	DocumentId custom = 0;
	int count = 0;
};

struct Forward {
	PeerId sender = 0;
	QString senderName;
	TimeId date = 0;
	MsgId originalId = 0;
	QString postAuthor;
	QString psaType;
	PeerId savedFromPeer = 0;
	MsgId savedFromMsgId = 0;
	PeerId savedFromSender = 0;
	QString savedFromName;
	TimeId savedDate = 0;
	bool savedOut = false;
	bool imported = false;
};

struct Version {
	TextWithEntities text;
	TimeId date = 0;
	TimeId replaced = 0;
	QByteArray media;
	UsageKind kind = UsageKind::Text;
	bool mediaRemoved = false;
	std::vector<SavedReaction> reactions;
};

struct Record {
	MsgId id = 0;
	TimeId date = 0;
	TimeId changed = 0;
	TimeId deleted = 0;
	PeerId from = 0;
	quint32 flags = 0;
	TextWithEntities text;
	MsgId replyTo = 0;
	MsgId topicRootId = 0;
	QString postAuthor;
	uint64 groupedId = 0;
	QByteArray media;
	std::vector<Version> versions;
	UsageKind kind = UsageKind::Text;
	std::vector<Stored> stored;
	std::vector<SavedReaction> reactions;
	std::optional<Forward> forward;
	int views = 0;
	TimeId editDate = 0;
};

struct Chat {
	Storage::FileKey file = 0;
	// Known from the loaded chat, kept in the index.
	std::optional<Saving::Kind> kind;
	bool loaded = false;
	// The file is there but can't be read now, "records" are only those that
	// were saved since. They are joined when it can be.
	bool unread = false;
	bool restored = false;
	base::flat_map<MsgId, Record> records;
};

struct Copy {
	PeerId peer = 0;
	MsgId original = 0;
};

bool KeepingForMe = false;

// Whether the message was deleted, not only marked as viewed.
[[nodiscard]] bool WasDeleted(const Record &record) {
	return record.deleted
		&& (!(record.flags & RecordFlag::Burned)
			|| (record.flags
				& (RecordFlag::BurnedUnsent | RecordFlag::BurnedRemoved)));
}

// The numbers of the kinds of formatting on the disk. Ours: they never change
// or get reused, whatever upstream does to the order of its enum. They are the
// numbers of upstream's enum in 7.5.3, so what was saved before reads as it is.
// A new kind of upstream gets the next free number here (and in EntityFromCode).
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(error: 4062) // A kind isn't handled in the switch.
#endif // _MSC_VER
[[nodiscard]] qint32 EntityCode(EntityType type) {
	switch (type) {
	case EntityType::Invalid: return 0;
	case EntityType::Url: return 1;
	case EntityType::CustomUrl: return 2;
	case EntityType::Email: return 3;
	case EntityType::Hashtag: return 4;
	case EntityType::Cashtag: return 5;
	case EntityType::Mention: return 6;
	case EntityType::MentionName: return 7;
	case EntityType::CustomEmoji: return 8;
	case EntityType::BotCommand: return 9;
	case EntityType::MediaTimestamp: return 10;
	case EntityType::Colorized: return 11;
	case EntityType::Phone: return 12;
	case EntityType::BankCard: return 13;
	case EntityType::TonAddress: return 14;
	case EntityType::Bold: return 15;
	case EntityType::Semibold: return 16;
	case EntityType::Italic: return 17;
	case EntityType::Underline: return 18;
	case EntityType::StrikeOut: return 19;
	case EntityType::Code: return 20;
	case EntityType::Pre: return 21;
	case EntityType::Blockquote: return 22;
	case EntityType::Spoiler: return 23;
	case EntityType::Subscript: return 24;
	case EntityType::Superscript: return 25;
	case EntityType::Marked: return 26;
	case EntityType::FormattedDate: return 27;
	}
	return 0;
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif // _MSC_VER

[[nodiscard]] EntityType EntityFromCode(qint32 code) {
	switch (code) {
	case 1: return EntityType::Url;
	case 2: return EntityType::CustomUrl;
	case 3: return EntityType::Email;
	case 4: return EntityType::Hashtag;
	case 5: return EntityType::Cashtag;
	case 6: return EntityType::Mention;
	case 7: return EntityType::MentionName;
	case 8: return EntityType::CustomEmoji;
	case 9: return EntityType::BotCommand;
	case 10: return EntityType::MediaTimestamp;
	case 11: return EntityType::Colorized;
	case 12: return EntityType::Phone;
	case 13: return EntityType::BankCard;
	case 14: return EntityType::TonAddress;
	case 15: return EntityType::Bold;
	case 16: return EntityType::Semibold;
	case 17: return EntityType::Italic;
	case 18: return EntityType::Underline;
	case 19: return EntityType::StrikeOut;
	case 20: return EntityType::Code;
	case 21: return EntityType::Pre;
	case 22: return EntityType::Blockquote;
	case 23: return EntityType::Spoiler;
	case 24: return EntityType::Subscript;
	case 25: return EntityType::Superscript;
	case 26: return EntityType::Marked;
	case 27: return EntityType::FormattedDate;
	}
	return EntityType::Invalid; // Saved by a newer version: just the text.
}

void WriteText(QDataStream &stream, const TextWithEntities &text) {
	stream << text.text << quint32(text.entities.size());
	for (const auto &entity : text.entities) {
		stream
			<< EntityCode(entity.type())
			<< qint32(entity.offset())
			<< qint32(entity.length())
			<< entity.data();
	}
}

[[nodiscard]] TextWithEntities ReadText(QDataStream &stream) {
	auto result = TextWithEntities();
	auto count = quint32();
	stream >> result.text >> count;
	for (auto i = quint32(); i != count; ++i) {
		auto code = qint32();
		auto offset = qint32();
		auto length = qint32();
		auto data = QString();
		stream >> code >> offset >> length >> data;
		if (stream.status() != QDataStream::Ok) {
			return result;
		}
		const auto type = EntityFromCode(code);
		auto entity = EntityInText(type, offset, length, data);
		if (type != EntityType::Invalid
			&& entity.validForText(result.text.size())) {
			result.entities.push_back(std::move(entity));
		}
	}
	return result;
}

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

struct ReadMedia {
	PhotoData *photo = nullptr;
	DocumentData *document = nullptr;
};

[[nodiscard]] ReadMedia DeserializeMedia(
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

void WriteReactions(
		QDataStream &stream,
		const std::vector<SavedReaction> &reactions) {
	stream << quint32(reactions.size());
	for (const auto &reaction : reactions) {
		stream
			<< reaction.emoji
			<< quint64(reaction.custom)
			<< qint32(reaction.count);
	}
}

[[nodiscard]] std::vector<SavedReaction> ReadReactions(QDataStream &stream) {
	auto result = std::vector<SavedReaction>();
	auto count = quint32();
	stream >> count;
	for (auto i = quint32(); i != count; ++i) {
		auto emoji = QString();
		auto custom = quint64();
		auto value = qint32();
		stream >> emoji >> custom >> value;
		if (stream.status() != QDataStream::Ok) {
			return {};
		}
		result.push_back({ emoji, DocumentId(custom), int(value) });
	}
	return result;
}

void WriteForward(QDataStream &stream, const std::optional<Forward> &forward) {
	stream << qint32(forward ? 1 : 0);
	if (!forward) {
		return;
	}
	stream
		<< quint64(SerializePeerId(forward->sender))
		<< forward->senderName
		<< qint32(forward->date)
		<< qint64(forward->originalId.bare)
		<< forward->postAuthor
		<< forward->psaType
		<< quint64(SerializePeerId(forward->savedFromPeer))
		<< qint64(forward->savedFromMsgId.bare)
		<< quint64(SerializePeerId(forward->savedFromSender))
		<< forward->savedFromName
		<< qint32(forward->savedDate)
		<< qint32(forward->savedOut ? 1 : 0)
		<< qint32(forward->imported ? 1 : 0);
}

[[nodiscard]] std::optional<Forward> ReadForward(QDataStream &stream) {
	auto has = qint32();
	stream >> has;
	if (!has) {
		return std::nullopt;
	}
	auto result = Forward();
	auto sender = quint64();
	auto date = qint32();
	auto originalId = qint64();
	auto savedFromPeer = quint64();
	auto savedFromMsgId = qint64();
	auto savedFromSender = quint64();
	auto savedDate = qint32();
	auto savedOut = qint32();
	auto imported = qint32();
	stream
		>> sender
		>> result.senderName
		>> date
		>> originalId
		>> result.postAuthor
		>> result.psaType
		>> savedFromPeer
		>> savedFromMsgId
		>> savedFromSender
		>> result.savedFromName
		>> savedDate
		>> savedOut
		>> imported;
	if (stream.status() != QDataStream::Ok) {
		return std::nullopt;
	}
	result.sender = DeserializePeerId(sender);
	result.date = date;
	result.originalId = originalId;
	result.savedFromPeer = DeserializePeerId(savedFromPeer);
	result.savedFromMsgId = savedFromMsgId;
	result.savedFromSender = DeserializePeerId(savedFromSender);
	result.savedDate = savedDate;
	result.savedOut = (savedOut != 0);
	result.imported = (imported != 0);
	return result;
}

[[nodiscard]] UsageKind ReadKind(quint32 kind) {
	return (kind < kUsageKindCount) ? UsageKind(kind) : UsageKind::File;
}

void WriteRecord(QDataStream &stream, const Record &record) {
	stream
		<< qint64(record.id.bare)
		<< qint32(record.date)
		<< qint32(record.changed)
		<< qint32(record.deleted)
		<< quint64(SerializePeerId(record.from))
		<< quint32(record.flags);
	WriteText(stream, record.text);
	stream
		<< qint64(record.replyTo.bare)
		<< qint64(record.topicRootId.bare)
		<< record.postAuthor
		<< quint64(record.groupedId)
		<< record.media
		<< quint32(record.versions.size());
	for (const auto &version : record.versions) {
		WriteText(stream, version.text);
		stream
			<< qint32(version.date)
			<< qint32(version.replaced)
			<< version.media
			<< quint32(version.kind)
			<< qint32(version.mediaRemoved ? 1 : 0);
		WriteReactions(stream, version.reactions);
	}
	stream << quint32(record.kind) << quint32(record.stored.size());
	for (const auto &stored : record.stored) {
		stream
			<< quint64(stored.key.high)
			<< quint64(stored.key.low)
			<< qint64(stored.size)
			<< quint32(stored.in)
			<< quint32(stored.kind)
			<< qint32(stored.version);
	}
	WriteReactions(stream, record.reactions);
	WriteForward(stream, record.forward);
	stream << qint32(record.views) << qint32(record.editDate);
}

[[nodiscard]] std::optional<Record> ReadRecord(
		QDataStream &stream,
		quint32 version) {
	auto result = Record();
	auto id = qint64();
	auto date = qint32();
	auto changed = qint32();
	auto deleted = qint32();
	auto from = quint64();
	auto flags = quint32();
	stream >> id >> date >> changed >> deleted >> from >> flags;
	result.text = ReadText(stream);
	auto replyTo = qint64();
	auto topicRootId = qint64();
	auto groupedId = quint64();
	auto versions = quint32();
	stream
		>> replyTo
		>> topicRootId
		>> result.postAuthor
		>> groupedId
		>> result.media
		>> versions;
	if (stream.status() != QDataStream::Ok) {
		return std::nullopt;
	}
	for (auto i = quint32(); i != versions; ++i) {
		auto entry = Version{ .text = ReadText(stream) };
		auto versionDate = qint32();
		auto replaced = qint32();
		stream >> versionDate >> replaced;
		if (version > 2) {
			auto kind = quint32();
			auto removed = qint32();
			stream >> entry.media >> kind >> removed;
			entry.kind = ReadKind(kind);
			entry.mediaRemoved = (removed != 0);
			entry.reactions = ReadReactions(stream);
		}
		if (stream.status() != QDataStream::Ok) {
			return std::nullopt;
		}
		entry.date = versionDate;
		entry.replaced = replaced;
		result.versions.push_back(std::move(entry));
	}
	if (version > 1) {
		auto kind = quint32();
		auto count = quint32();
		stream >> kind >> count;
		for (auto i = quint32(); i != count; ++i) {
			auto high = quint64();
			auto low = quint64();
			auto size = qint64();
			stream >> high >> low >> size;
			auto entry = Stored{ .key = { high, low }, .size = size };
			if (version > 2) {
				auto in = quint32();
				auto storedKind = quint32();
				auto storedVersion = qint32();
				stream >> in >> storedKind >> storedVersion;
				entry.in = (in <= quint32(StoredIn::File))
					? StoredIn(in)
					: StoredIn::Cache;
				entry.kind = ReadKind(storedKind);
				entry.version = storedVersion;
			}
			result.stored.push_back(entry);
		}
		if (stream.status() != QDataStream::Ok) {
			return std::nullopt;
		}
		result.kind = ReadKind(kind);
		if (version < 3) {
			for (auto &entry : result.stored) {
				entry.kind = result.kind;
			}
		}
	}
	if (version > 2) {
		result.reactions = ReadReactions(stream);
		result.forward = ReadForward(stream);
		if (stream.status() != QDataStream::Ok) {
			return std::nullopt;
		}
	}
	if (version > 3) {
		auto views = qint32();
		auto editDate = qint32();
		stream >> views >> editDate;
		if (stream.status() != QDataStream::Ok) {
			return std::nullopt;
		}
		result.views = std::max(views, 0);
		result.editDate = editDate;
	}
	result.id = id;
	result.date = date;
	result.changed = changed;
	result.deleted = deleted;
	result.from = DeserializePeerId(from);
	result.flags = flags;
	result.replyTo = replyTo;
	result.topicRootId = topicRootId;
	result.groupedId = groupedId;
	return result;
}

// Both are of one message: "was" is from the file that couldn't be read when
// "now" was saved.
void Unite(Record &now, Record &&was) {
	if (!now.deleted && was.deleted) {
		std::swap(now, was);
	}
	now.changed = std::max(now.changed, was.changed);
	for (auto &version : was.versions) {
		const auto replaced = version.replaced;
		const auto i = ranges::find(
			now.versions,
			replaced,
			&Version::replaced);
		if (i != end(now.versions) && i->text == version.text) {
			continue;
		}
		// Files go by this time, so it can't be the same for two of them.
		while (ranges::contains(
				now.versions,
				version.replaced,
				&Version::replaced)) {
			++version.replaced;
		}
		if (version.replaced != replaced) {
			for (auto &entry : was.stored) {
				if (entry.version == replaced) {
					entry.version = version.replaced;
				}
			}
		}
		now.versions.push_back(std::move(version));
	}
	ranges::stable_sort(now.versions, ranges::less(), &Version::replaced);
	for (const auto &entry : was.stored) {
		const auto known = ranges::any_of(now.stored, [&](const Stored &e) {
			return (e.key == entry.key) && (e.version == entry.version);
		});
		if (!known) {
			now.stored.push_back(entry);
		}
	}
}

void Unite(
		base::flat_map<MsgId, Record> &now,
		base::flat_map<MsgId, Record> &&was) {
	for (auto &[id, record] : was) {
		const auto i = now.find(id);
		if (i == end(now)) {
			now.emplace(id, std::move(record));
		} else {
			Unite(i->second, std::move(record));
		}
	}
}

// False if not all of them could be read.
[[nodiscard]] bool ReadRecords(
		QDataStream &stream,
		quint32 version,
		base::flat_map<MsgId, Record> &to) {
	auto count = quint32();
	stream >> count;
	for (auto i = quint32(); i != count; ++i) {
		auto record = ReadRecord(stream, version);
		if (!record) {
			return false;
		}
		const auto id = record->id;
		to.emplace(id, std::move(*record));
	}
	return (stream.status() == QDataStream::Ok);
}

void WriteRecords(
		QDataStream &stream,
		const base::flat_map<MsgId, Record> &records) {
	stream << quint32(records.size());
	for (const auto &[id, record] : records) {
		WriteRecord(stream, record);
	}
}

[[nodiscard]] QString Folder(not_null<Main::Account*> account) {
	return account->local().basePath() + u"tghub/"_q;
}

[[nodiscard]] TextWithEntities PreviousText(
		not_null<const HistoryItem*> item,
		bool formatting) {
	auto result = item->originalText();
	if (!formatting) {
		result.entities.clear();
	}
	return result;
}

// What a message we can't show as it was is about, before its text.
[[nodiscard]] TextWithEntities DescribedText(
		not_null<HistoryItem*> item,
		bool formatting) {
	auto result = PreviousText(item, formatting);
	const auto media = item->media();
	if (!media || media->photo() || media->document()) {
		return result;
	}
	auto described = media->notificationText();
	if (described.text.isEmpty()) {
		return result;
	} else if (!formatting) {
		described.entities.clear();
	}
	if (!result.text.isEmpty() && !described.text.contains(result.text)) {
		described.append(u"\n"_q).append(result);
	}
	return described;
}

[[nodiscard]] UsageKind KindOf(Data::Media *media) {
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

// The bytes without which the media can't be shown or opened here, so a
// copy without them would download it from the server. None for a sticker:
// stickers are not copied.
[[nodiscard]] std::optional<Storage::Cache::Key> MainKey(
		PhotoData *photo,
		DocumentData *document) {
	if (photo) {
		return photo->location(Data::PhotoSize::Large).file().cacheKey();
	} else if (document && !document->sticker()) {
		return document->cacheKey();
	}
	return std::nullopt;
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
	auto result = int64(record.text.text.size());
	for (const auto &version : record.versions) {
		result += version.text.text.size();
	}
	return result * int64(sizeof(QChar));
}

[[nodiscard]] uint64 MediaId(Data::Media *media) {
	if (!media) {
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

struct FileCopy {
	PeerId peer = 0;
	MsgId id = 0;
	DocumentId document = 0;
	QString path;
	int64 size = 0;
	UsageKind kind = UsageKind::File;
	TimeId version = 0;
};

[[nodiscard]] Storage::Cache::Key ChunkKey(DocumentId document, int index) {
	return { kChunkTag | uint64(index), uint64(document) };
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

[[nodiscard]] TextWithEntities WithMediaRemoved(TextWithEntities text) {
	auto result = TextWithEntities{ Text(Phrase::MediaRemoved) };
	result.entities.push_back(
		EntityInText(EntityType::Italic, 0, result.text.size()));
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

// Nothing if it isn't a reply: an empty MTP value has no type, and asking for
// it is a failed assertion.
[[nodiscard]] std::optional<MTPMessageReplyHeader> ReplyToMTP(
		const Record &record) {
	using Flag = MTPDmessageReplyHeader::Flag;
	const auto topic = record.topicRootId;
	const auto inTopic = topic && (topic != MsgId(Data::ForumTopic::kGeneralId));
	const auto to = record.replyTo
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
		peerToMTP(record.from ? record.from : peer->id),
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
			Data::MediaPhoto::Args()));
	} else if (const auto document = descriptor.document) {
		const auto video = document->video();
		result->overrideMedia(std::make_unique<Data::MediaFile>(
			result,
			not_null<DocumentData*>(document),
			Data::MediaFile::Args{
				.hasQualitiesList = video && !video->qualities.empty(),
				.skipPremiumEffect = !session->premium(),
			}));
	}
	result->setText(std::move(descriptor.text));
	return result;
}

class State final : public base::has_weak_ptr {
public:
	explicit State(not_null<Main::Session*> session);
	~State();

	void deleted(
		const std::vector<not_null<HistoryItem*>> &items,
		bool byMe,
		bool burned = false);
	void markViewed(not_null<HistoryItem*> item);
	void cleared(not_null<History*> history);
	void edited(
		not_null<HistoryItem*> item,
		const HistoryMessageEdition &edition);
	void restore(not_null<History*> history);
	void copyRemoved(not_null<const HistoryItem*> item);
	[[nodiscard]] HistoryItem *rowCopy(
		PeerId peer,
		MsgId topicRootId,
		HistoryItem *last);

	[[nodiscard]] const Copy *copy(not_null<const HistoryItem*> item) const;
	[[nodiscard]] const Record *record(not_null<const HistoryItem*> item);
	void removeVersion(not_null<const HistoryItem*> item, int index);
	[[nodiscard]] const Saving::Settings &settings() const;

	[[nodiscard]] std::vector<ChatUsage> usage();
	// False if some of it can't be read now and stays.
	bool clearUsage(PeerId peer, const std::vector<UsageKind> &kinds);
	[[nodiscard]] std::vector<const Record*> deletedIn(PeerId peer);
	bool clearDeleted(PeerId peer); // The same.
	[[nodiscard]] HistoryItem *findCopy(PeerId peer, MsgId original) const;

	void putBack(const Record &record, Fn<void()> done);
	// The media of the message or of a version can be shown from what we
	// keep, without the server.
	[[nodiscard]] bool mediaKept(
		const Record &record,
		TimeId version,
		PhotoData *photo,
		DocumentData *document) const;
	void registerFiles(PeerId peer, const Record &record);
	[[nodiscard]] auto fileLoader(not_null<const DocumentData*> document)
	-> std::unique_ptr<Media::Streaming::Loader>;
	void readChunk(Storage::Cache::Key key, FnMut<void(QByteArray&&)> done);

private:
	bool readIndex(); // False if it is there, but can't be read.
	bool writeIndex(bool sync);
	[[nodiscard]] Chat &chat(PeerId peer);
	void load(PeerId peer, Chat &chat);
	[[nodiscard]] bool read(
		PeerId peer,
		const Chat &chat,
		base::flat_map<MsgId, Record> &to);
	[[nodiscard]] bool hasUnread() const;
	[[nodiscard]] std::vector<PeerId> readUnread();
	void readAgain();
	void readLater();
	void writeLater();
	void changed(PeerId peer);
	void noteKind(not_null<PeerData*> peer);
	[[nodiscard]] Saving::Kind kindOf(PeerId peer, const Chat &chat) const;
	void save();
	[[nodiscard]] bool write(bool sync);
	void cleanup();
	void forget(PeerId peer, MsgId original);

	[[nodiscard]] HistoryItem *createCopy(
		not_null<History*> history,
		const Record &record,
		PhotoData *photo,
		DocumentData *document);
	[[nodiscard]] Storage::Cache::Database &media();
	[[nodiscard]] bool wants(PeerId peer, MsgId id, TimeId version);
	void storeMedia(
		PeerId peer,
		MsgId id,
		Data::Media *media,
		UsageKind kind,
		TimeId version,
		Fn<void(bool kept)> known);
	void mediaKnown(PeerId peer, MsgId id, TimeId version, bool kept);
	void mediaLost(Record &record, PeerId peer, TimeId version);
	void storeUncached(
		PeerId peer,
		MsgId id,
		not_null<DocumentData*> document,
		UsageKind kind,
		TimeId version,
		Fn<void(bool kept)> known);
	void storeFile(std::shared_ptr<FileCopy> copy, int index);
	void chunkStored(std::shared_ptr<FileCopy> copy, int index, int64 size);
	void dropFile(std::shared_ptr<FileCopy> copy);
	void stored(
		PeerId peer,
		MsgId id,
		Stored entry,
		Storage::Cache::Database::TaggedValue &&value);
	void dropStored(Record &record);
	void release(const std::vector<Stored> &entries);
	// Without the bytes of its media the copy shows that the media was
	// removed, unless they are known to be on their way (kept).
	void restoreCopy(
		not_null<History*> history,
		const Record &record,
		bool kept = false);
	void restored(PeerId peer, MsgId id);
	// True if the copy is created already, not after its media is read.
	bool restoreOne(not_null<History*> history, const Record &record);
	[[nodiscard]] const Record *rowRecord(
		PeerId peer,
		MsgId topicRootId,
		HistoryItem *last);
	void createRowCopy(PeerId peer, MsgId topicRootId);
	void refreshRow(not_null<History*> history, MsgId topicRootId);
	void replaceCopy(PeerId peer, const Record &record);

	const not_null<Main::Session*> _session;
	const QString _folder;
	const MTP::AuthKeyPtr _key;
	ArchiveFiles _archive;
	rpl::variable<Saving::Settings> _settings;
	base::flat_map<PeerId, Chat> _chats;
	base::flat_map<not_null<const HistoryItem*>, Copy> _copies;
	std::optional<Storage::DatabasePointer> _media;
	base::flat_map<DocumentId, std::pair<PeerId, MsgId>> _files;
	base::flat_map<PeerId, TimeId> _cleared;
	// Whether the media is kept isn't known yet, mediaKnown() makes a copy.
	base::flat_set<std::pair<PeerId, MsgId>> _storing;
	base::flat_set<std::pair<PeerId, MsgId>> _rowRequests;
	base::flat_set<PeerId> _dirty;
	bool _indexDirty = false;
	bool _indexUnread = false; // As Chat::unread, then all of them are.
	std::vector<QString> _laterRead; // Removed when all of it is saved.
	bool _laterUnread = false; // Some of these files couldn't be read.
	base::Timer _saveTimer;
	base::Timer _cleanupTimer;
	base::Timer _readTimer;
	crl::time _readDelay = kReadRetryFirst;
	rpl::lifetime _lifetime;

};

[[nodiscard]] auto &States() {
	static auto result = base::flat_map<
		not_null<Main::Session*>,
		std::unique_ptr<State>>();
	return result;
}

[[nodiscard]] State *Lookup(not_null<Main::Session*> session) {
	auto &states = States();
	const auto i = states.find(session);
	return (i != end(states)) ? i->second.get() : nullptr;
}

[[nodiscard]] State *Lookup(not_null<const HistoryItem*> item) {
	return Lookup(&item->history()->session());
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

State::State(not_null<Main::Session*> session)
: _session(session)
, _folder(Folder(&session->account()))
, _key(session->local().peekLegacyLocalKey())
, _archive(_folder, _key)
, _settings(Saving::Value(session))
, _saveTimer([=] { readAgain(); save(); })
, _cleanupTimer([=] { cleanup(); })
, _readTimer([=] { readAgain(); }) {
	if (!readIndex()) {
		LOG(("TGHub Error: Could not read the message history index."));
		_indexUnread = true;
		_readTimer.callOnce(_readDelay);
	}
	readLater();
	_session->data().itemRemoved(
	) | rpl::on_next([=](not_null<const HistoryItem*> item) {
		_copies.remove(item);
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
	auto chats = std::vector<std::pair<PeerId, Chat>>();
	const auto result = _archive.read(kIndexName, kIndexVersion, [&](
			QDataStream &stream,
			quint32 version) {
		auto count = quint32();
		stream >> count;
		for (auto i = quint32(); i != count; ++i) {
			auto peer = quint64();
			auto key = quint64();
			auto kind = qint32(-1);
			stream >> peer >> key;
			if (version > 1) {
				stream >> kind;
			}
			if (stream.status() != QDataStream::Ok) {
				return false;
			}
			auto chat = Chat{ .file = key };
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
		_indexDirty = true;
		_saveTimer.callOnce(kSaveDelay);
	}
	auto known = base::flat_set<QString>();
	for (const auto &[peer, read] : chats) {
		// Some may have been saved since the start, see readUnread().
		auto &chat = _chats[peer];
		chat.file = read.file;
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
	auto data = EncryptedDescriptor(8 + count * 20);
	data.stream << kIndexVersion << count;
	for (const auto &[peer, chat] : _chats) {
		if (chat.file) {
			data.stream
				<< quint64(SerializePeerId(peer))
				<< quint64(chat.file)
				<< qint32(chat.kind ? int(*chat.kind) : -1);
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

bool State::read(
		PeerId peer,
		const Chat &chat,
		base::flat_map<MsgId, Record> &to) {
	if (_indexUnread) {
		return false;
	} else if (!chat.file || !_key) {
		return true;
	}
	const auto result = _archive.read(ToFilePart(chat.file), kChatVersion, [&](
			QDataStream &stream,
			quint32 version) {
		return ReadRecords(stream, version, to);
	});
	if (result == ArchiveFiles::Result::Damaged) {
		LOG(("TGHub Error: Saved messages of a chat are damaged, %1 are read."
			).arg(to.size()));
		changed(peer);
	}
	return (result != ArchiveFiles::Result::Unread);
}

void State::load(PeerId peer, Chat &chat) {
	chat.loaded = true;
	auto records = base::flat_map<MsgId, Record>();
	if (read(peer, chat, records)) {
		chat.records = std::move(records);
		return;
	}
	LOG(("TGHub Error: Could not read saved messages of a chat."));
	chat.unread = true;
	if (!_readTimer.isActive()) {
		_readTimer.callOnce(_readDelay);
	}
}

bool State::hasUnread() const {
	return _indexUnread
		|| ranges::any_of(_chats, [](const auto &pair) {
			return pair.second.unread;
		});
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
	}
	for (auto &[peer, chat] : _chats) {
		auto was = base::flat_map<MsgId, Record>();
		if (!chat.unread || !read(peer, chat, was)) {
			continue;
		}
		chat.unread = false;
		Unite(chat.records, std::move(was));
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
		if (const auto history = _session->data().historyLoaded(peer)) {
			_chats[peer].restored = false;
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
				const auto good = ReadRecords(stream, version, chat.records);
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
			Unite(chat.records, std::move(was.records));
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
			&& !chat.records.empty()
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
		WriteRecords(data.stream, chat.records);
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

Saving::Kind State::kindOf(PeerId peer, const Chat &chat) const {
	return chat.kind
		? *chat.kind
		: Saving::KindOf(_session->data().peer(peer));
}

void State::changed(PeerId peer) {
	_dirty.emplace(peer);
	_saveTimer.callOnce(kSaveDelay);
}

void State::save() {
	_saveTimer.cancel();
	if (!_key || _indexUnread) {
		return; // What waits is written after readAgain().
	}
	// What was taken from another file has to be on the disk before that one
	// is removed.
	const auto sync = !_laterRead.empty();
	if (!write(sync)) {
		LOG(("TGHub Error: Could not write saved messages."));
		_saveTimer.callOnce(kSaveRetryDelay);
	} else if (sync && !hasUnread()) {
		for (const auto &name : base::take(_laterRead)) {
			_archive.clear(name);
		}
	}
}

bool State::write(bool sync) {
	auto result = true;
	auto left = base::flat_set<PeerId>();
	for (const auto peer : base::take(_dirty)) {
		const auto i = _chats.find(peer);
		if (i == end(_chats)) {
			continue;
		}
		auto &chat = i->second;
		if (chat.unread) {
			left.emplace(peer);
			continue;
		} else if (chat.records.empty()) {
			if (chat.file) {
				_archive.clear(ToFilePart(base::take(chat.file)));
				_indexDirty = true;
			}
			continue;
		}
		if (!chat.file) {
			chat.file = GenerateKey(_folder);
			_indexDirty = true;
		}
		// With a size (a hint, the buffer grows): without one there is no
		// buffer to write to, only the reading side makes such a descriptor.
		auto data = EncryptedDescriptor(quint32(
			8 + chat.records.size() * kRecordSizeHint));
		data.stream << kChatVersion;
		WriteRecords(data.stream, chat.records);
		if (!_archive.write(ToFilePart(chat.file), data, sync)) {
			left.emplace(peer);
			result = false;
		}
	}
	for (const auto peer : left) {
		_dirty.emplace(peer);
	}
	return (!_indexDirty || writeIndex(sync)) && result;
}

void State::cleanup() {
	_cleanupTimer.callOnce(kCleanupPeriod);
	if (_indexUnread) {
		return;
	}
	const auto &settings = this->settings();
	const auto now = base::unixtime::now();
	for (auto &[peer, chat] : _chats) {
		const auto days = settings.retention(kindOf(peer, chat));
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
			if (record.changed < till) {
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
	if (const auto copy = findCopy(peer, original)) {
		_copies.remove(copy);
		copy->destroy();
	}
	if (const auto history = _session->data().historyLoaded(peer)) {
		refreshRow(history, topicRootId);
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
		const Record &record,
		PhotoData *photo,
		DocumentData *document) {
	const auto removed = (record.flags & RecordFlag::MediaRemoved) != 0;
	const auto result = MakeItem(history, {
		.id = _session->data().nextLocalMessageId(),
		.localFlags = MessageFlag::HistoryEntry | MessageFlag::Local,
		.record = &record,
		.date = record.date,
		.text = removed ? WithMediaRemoved(record.text) : record.text,
		.photo = removed ? nullptr : photo,
		.document = removed ? nullptr : document,
		.reactions = &record.reactions,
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
			if (known && known->deleted && !WasDeleted(*known)) {
				auto &viewed = this->chat(peer->id).records[item->id];
				viewed.flags |= RecordFlag::BurnedRemoved;
				viewed.changed = viewed.deleted = now;
				changed(peer->id);
				if (const auto copy = findCopy(peer->id, item->id)) {
					history->owner().requestItemViewRefresh(copy);
				}
				continue;
			}
		}
		if (byMe && copy(item)) {
			const auto original = _copies[item].original;
			_copies.remove(item);
			forget(peer->id, original);
			continue;
		} else if (byMe && !KeepingForMe) {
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
		if (const auto known = record(item); known && known->deleted) {
			continue;
		}
		const auto &settings = this->settings();
		const auto formatting = (settings.flags & Saving::Flag::Formatting);
		// Self-destructing media follows only "Save deleted" (as AyuGram).
		const auto selfDestructing = item->media()
			&& item->media()->ttlSeconds();
		const auto withMedia = selfDestructing || Saving::SavesMedia(peer);
		const auto opened = selfDestructing
			&& !item->out()
			&& !item->isUnreadMedia();
		noteKind(peer);
		auto &chat = this->chat(peer->id);
		auto &record = chat.records[item->id];
		record.id = item->id;
		record.date = item->date();
		record.changed = now;
		record.deleted = now;
		record.from = item->from()->id;
		record.flags = (item->out() ? RecordFlag::Out : 0)
			| (item->isPost() ? RecordFlag::Post : 0)
			| (burned
				? RecordFlag::Burned
				: opened
				? (RecordFlag::Burned | RecordFlag::BurnedUnsent)
				: 0);
		record.text = DescribedText(item, formatting);
		record.replyTo = item->replyToId();
		record.topicRootId = item->topicRootId();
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
		record.kind = record.media.isEmpty()
			? UsageKind::Text
			: KindOf(media);
		if (!withMedia && HasMedia(media)) {
			record.flags |= RecordFlag::MediaRemoved;
		}
		changed(peer->id);
		if (findCopy(peer->id, item->id)) {
			continue;
		} else if (record.media.isEmpty()) {
			[[maybe_unused]] const auto copy = createCopy(
				history,
				record,
				nullptr,
				nullptr);
			histories.emplace(history);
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
}

void State::cleared(not_null<History*> history) {
	const auto peer = history->peer->id;
	// What my clearing deletes isn't kept for a minute.
	_cleared[peer] = base::unixtime::now();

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
		} else if (!record.deleted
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
			if (record.deleted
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
		if (i != end(records) && restoreOne(history, i->second)) {
			now = true;
		}
	}
	if (now) {
		if (chat(peer).restored) {
			history->checkLocalMessages();
		}
		refreshRow(history, topicRootId);
	}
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
		|| item->out()
		|| item->isService()
		|| edition.isEditHide
		|| !Saving::SavesEdits(peer)) {
		return;
	}
	const auto &was = item->originalText();
	const auto &now = edition.textWithEntities;
	const auto textChanged = (was.text != now.text)
		|| (was.entities != now.entities);
	const auto mediaChanged = edition.mtpMedia
		&& (MediaId(item->media()) != MediaId(edition.mtpMedia));
	if (!textChanged && !mediaChanged) {
		return;
	}
	if (const auto known = record(item); known && known->deleted) {
		return;
	}
	const auto &settings = this->settings();
	const auto formatting = (settings.flags & Saving::Flag::Formatting);
	const auto media = Saving::SavesMedia(peer) ? item->media() : nullptr;
	noteKind(peer);
	auto &chat = this->chat(peer->id);
	auto &record = chat.records[item->id];
	const auto edited = item->Get<HistoryMessageEdited>();
	record.id = item->id;
	record.date = item->date();
	record.from = item->from()->id;
	record.flags = (item->out() ? RecordFlag::Out : 0)
		| (item->isPost() ? RecordFlag::Post : 0);
	record.replyTo = item->replyToId();
	record.topicRootId = item->topicRootId();
	if (const auto signature = item->Get<HistoryMessageSigned>()) {
		record.postAuthor = signature->author;
	}
	record.groupedId = item->groupId().raw();
	record.forward = SaveForward(item);
	record.changed = base::unixtime::now();
	auto version = Version{
		.text = DescribedText(item, formatting),
		.date = edited ? edited->date : item->date(),
		.replaced = record.changed,
		.media = SerializeMedia(media),
		.reactions = ((settings.flags & Saving::Flag::Reactions)
			? SaveReactions(item)
			: std::vector<SavedReaction>()),
	};
	version.kind = version.media.isEmpty()
		? UsageKind::Text
		: KindOf(media);
	record.versions.push_back(std::move(version));
	changed(peer->id);
	if (mediaChanged && media) {
		// A caption edit keeps the media, it is still in the message.
		const auto weak = base::make_weak(this);
		const auto peerId = peer->id;
		const auto id = item->id;
		const auto version = record.changed;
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
	if (chat.restored) {
		return;
	}
	noteKind(history->peer);
	chat.restored = true;
	auto now = false;
	for (const auto &[id, record] : chat.records) {
		if (record.deleted && restoreOne(history, record)) {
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
		return (e.in != StoredIn::File);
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
	if (entries.empty()) {
		done();
		return;
	}
	const auto weak = base::make_weak(this);
	const auto left = std::make_shared<int>(int(entries.size()));
	const auto one = [=] {
		crl::on_main(weak, [=] {
			if (!--*left) {
				done();
			}
		});
	};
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
	auto media = (record.flags & RecordFlag::MediaRemoved)
		? ReadMedia()
		: DeserializeMedia(_session, record.media);
	if ((media.photo || media.document)
		&& !kept
		&& !mediaKept(record, 0, media.photo, media.document)) {
		auto &records = chat(peer).records;
		if (const auto i = records.find(record.id); i != end(records)) {
			mediaLost(i->second, peer, 0);
		}
		media = ReadMedia();
	}
	registerFiles(history->peer->id, record);
	[[maybe_unused]] const auto copy = createCopy(
		history,
		record,
		media.photo,
		media.document);
}

void State::restored(PeerId peer, MsgId id) {
	const auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records) || !i->second.deleted || findCopy(peer, id)) {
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
	auto &stored = record.stored;
	auto removed = std::vector<Stored>();
	for (const auto &entry : stored) {
		if (entry.version == version) {
			removed.push_back(entry);
		}
	}
	stored.erase(
		ranges::remove(stored, version, &Stored::version),
		end(stored));
	release(removed);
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
	}
}

// An unfinished copy of a file is of no use.
void State::dropFile(std::shared_ptr<FileCopy> copy) {
	auto &records = chat(copy->peer).records;
	const auto i = records.find(copy->id);
	if (i == end(records)) {
		return;
	}
	auto &stored = i->second.stored;
	auto removed = std::vector<Stored>();
	const auto from = ranges::remove_if(stored, [&](const Stored &entry) {
		const auto mine = (entry.in == StoredIn::File)
			&& (entry.key.low == uint64(copy->document));
		if (mine) {
			removed.push_back(entry);
		}
		return mine;
	});
	if (from != end(stored)) {
		stored.erase(from, end(stored));
		changed(copy->peer);
		release(removed);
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
		auto entry = ChatUsage{ .peer = peer, .kind = kindOf(peer, chat) };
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

bool State::clearUsage(PeerId peer, const std::vector<UsageKind> &kinds) {
	readAgain();
	auto result = !_indexUnread;
	const auto text = ranges::contains(kinds, UsageKind::Text);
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
		for (auto &[msgId, record] : chat.records) {
			if (text) {
				forgotten.push_back(msgId);
				continue;
			}
			auto &stored = record.stored;
			auto removed = std::vector<Stored>();
			const auto from = ranges::remove_if(stored, [&](const Stored &e) {
				if (cleared(e.kind)) {
					removed.push_back(e);
					return true;
				}
				return false;
			});
			auto changed = (from != end(stored));
			stored.erase(from, end(stored));
			release(removed);
			for (auto &version : record.versions) {
				if (!version.media.isEmpty() && cleared(version.kind)) {
					version.media = QByteArray();
					version.mediaRemoved = true;
					changed = true;
				}
			}
			if (!record.media.isEmpty() && cleared(record.kind)) {
				record.media = QByteArray();
				record.flags |= RecordFlag::MediaRemoved;
				changed = true;
				replaceCopy(id, record);
			}
			if (changed) {
				this->changed(id);
			}
		}
		for (const auto msgId : forgotten) {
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
		if (record.deleted) {
			result.push_back(&record);
		}
	}
	return result;
}

bool State::clearDeleted(PeerId peer) {
	readAgain();
	if (chat(peer).unread) {
		return false;
	}
	auto forgotten = std::vector<MsgId>();
	for (const auto &[id, record] : chat(peer).records) {
		if (record.deleted) {
			forgotten.push_back(id);
		}
	}
	for (const auto id : forgotten) {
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

void State::removeVersion(not_null<const HistoryItem*> item, int index) {
	const auto copy = this->copy(item);
	const auto peer = copy ? copy->peer : item->history()->peer->id;
	const auto id = copy ? copy->original : item->id;
	auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records) || index < 0 || index >= i->second.versions.size()) {
		return;
	}
	auto &versions = i->second.versions;
	const auto replaced = versions[index].replaced;
	versions.erase(begin(versions) + index);
	if (versions.empty() && !i->second.deleted) {
		dropStored(i->second);
		records.erase(i);
	} else {
		auto &stored = i->second.stored;
		auto removed = std::vector<Stored>();
		for (const auto &entry : stored) {
			if (entry.version == replaced) {
				removed.push_back(entry);
			}
		}
		stored.erase(ranges::remove(stored, replaced, &Stored::version), end(stored));
		release(removed);
	}
	changed(peer);
}

void ShowVersions(
	std::shared_ptr<ChatHelpers::Show> show,
	not_null<const HistoryItem*> item);

void ShowDeleted(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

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

KeepForMe::KeepForMe(bool keep) : _was(KeepingForMe) {
	KeepingForMe = keep;
}

KeepForMe::~KeepForMe() {
	KeepingForMe = _was;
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
	if (record && !record->versions.empty()) {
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
	return state && !(record && record->deleted);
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
		&& !record->versions.empty()
		&& Interface::Has(Interface::Option::MenuEditHistory)) {
		menu->addAction(Text(Phrase::EditHistory), [=] {
			if (const auto item = session->data().message(id)) {
				ShowVersions(show, item);
			}
		}, &st::menuIconRestore);
	}
	if (HoldsSelfDestruct(item) && !item->isUnreadMedia()) {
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
				show->show(Ui::MakeConfirmBox({
					.text = Value(Phrase::ClearDeletedSure),
					.confirmed = [=](Fn<void()> close) {
						const auto state = Lookup(session);
						if (state && !state->clearDeleted(peerId)) {
							show->showToast(Text(Phrase::SavedUnread));
						}
						close();
					},
					.confirmText = tr::lng_box_delete(),
					.confirmStyle = &st::attentionBoxButton,
				}));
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
		const std::vector<UsageKind> &kinds) {
	const auto state = Lookup(session);
	return !state || state->clearUsage(peer, kinds);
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
					.text = record->text,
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
			const auto show = box->uiShow();
			show->show(Ui::MakeConfirmBox({
				.text = Value(Phrase::ClearDeletedSure),
				.confirmed = [=](Fn<void()> close) {
					const auto state = Lookup(session);
					if (state && !state->clearDeleted(peerId)) {
						show->showToast(Text(Phrase::SavedUnread));
					}
					close();
					if (weakBox) {
						weakBox->closeBox();
					}
				},
				.confirmText = tr::lng_box_delete(),
				.confirmStyle = &st::attentionBoxButton,
			}));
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
					const ReadMedia &media,
					bool mediaRemoved,
					const std::vector<SavedReaction> *reactions,
					int index) {
				const auto when = langDateTimeFull(
					base::unixtime::parse(date));
				Ui::AddSubsectionTitle(
					content,
					rpl::single((index >= 0)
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
					.text = (mediaRemoved
						? WithMediaRemoved(std::move(text))
						: std::move(text)),
					.photo = mediaRemoved ? nullptr : media.photo,
					.document = mediaRemoved ? nullptr : media.document,
					.reactions = reactions,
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
				if (index >= 0) {
					const auto remove = buttons->add(
						object_ptr<Ui::LinkButton>(
							buttons,
							tr::lng_context_delete_msg(tr::now)));
					remove->setClickedCallback([=] {
						const auto item = session->data().message(id);
						const auto state = Lookup(session);
						if (item && state) {
							state->removeVersion(item, index);
						}
						box->closeBox();
					});
				}
				Ui::AddSkip(content);
			};
			const auto &versions = record->versions;
			for (auto i = 0; i != int(versions.size()); ++i) {
				const auto &version = versions[i];
				const auto media = DeserializeMedia(session, version.media);
				const auto alive = Lookup(session);
				const auto kept = (!media.photo && !media.document)
					|| (alive && alive->mediaKept(
						*record,
						version.replaced,
						media.photo,
						media.document));
				addVersion(
					version.text,
					version.replaced ? version.replaced : version.date,
					media,
					version.mediaRemoved || !kept,
					&version.reactions,
					i);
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
				ReadMedia{
					.photo = media ? media->photo() : nullptr,
					.document = media ? media->document() : nullptr,
				},
				false,
				&now,
				-1);
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		}));
	});
}

} // namespace
} // namespace TGHub::MessageHistory
