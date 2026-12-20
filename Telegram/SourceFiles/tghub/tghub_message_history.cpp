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
#include "core/application.h"
#include "core/version.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/history_item_edition.h"
#include "lang/lang_keys.h"
#include "apiwrap.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "storage/details/storage_file_utilities.h"
#include "storage/file_download.h"
#include "storage/storage_databases.h"
#include "storage/storage_encryption.h"
#include "storage/serialize_document.h"
#include "storage/storage_account.h"
#include "tghub/tghub_lang.h"
#include "tghub/tghub_saving.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/text/text_utilities.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/vertical_list.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"

#include <QtGui/QGuiApplication>
#include <QtGui/QClipboard>

namespace TGHub::MessageHistory {

using namespace Storage::details;

namespace {

const auto kIndexName = u"index"_q;
constexpr auto kIndexVersion = quint32(1);
constexpr auto kChatVersion = quint32(2);
constexpr auto kSaveDelay = crl::time(1000);
constexpr auto kTranslucentOpacity = 0.5;
constexpr auto kCleanupDelay = crl::time(10 * 1000);
constexpr auto kCleanupPeriod = crl::time(24 * 60 * 60 * 1000);
// Clearing the history on the server comes back as a channel update.
constexpr auto kClearedSuppress = TimeId(60);
constexpr auto kDeletedListLimit = 200;
// Copies of one album share a group of their own, apart from the rest
// of the album that is still there.
constexpr auto kGroupSalt = uint64(0x5447487542000000ULL);

enum class MediaKind : quint32 {
	None,
	Photo,
	Document,
};

enum RecordFlag : quint32 {
	Out = (1U << 0),
	Post = (1U << 1),
	Burned = (1U << 2),
	MediaRemoved = (1U << 3),
};

struct Stored {
	Storage::Cache::Key key;
	int64 size = 0;
};

struct Version {
	TextWithEntities text;
	TimeId date = 0;
	TimeId replaced = 0;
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
};

struct Chat {
	Storage::FileKey file = 0;
	bool loaded = false;
	bool restored = false;
	base::flat_map<MsgId, Record> records;
};

struct Copy {
	PeerId peer = 0;
	MsgId original = 0;
};

bool KeepingForMe = false;

void WriteText(QDataStream &stream, const TextWithEntities &text) {
	stream << text.text << quint32(text.entities.size());
	for (const auto &entity : text.entities) {
		stream
			<< qint32(entity.type())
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
		auto type = qint32();
		auto offset = qint32();
		auto length = qint32();
		auto data = QString();
		stream >> type >> offset >> length >> data;
		if (stream.status() != QDataStream::Ok) {
			return result;
		}
		auto entity = EntityInText(EntityType(type), offset, length, data);
		if (entity.validForText(result.text.size())) {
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
		stream << qint32(version.date) << qint32(version.replaced);
	}
	stream << quint32(record.kind) << quint32(record.stored.size());
	for (const auto &stored : record.stored) {
		stream
			<< quint64(stored.key.high)
			<< quint64(stored.key.low)
			<< qint64(stored.size);
	}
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
			result.stored.push_back({ { high, low }, size });
		}
		if (stream.status() != QDataStream::Ok) {
			return std::nullopt;
		}
		result.kind = (kind < kUsageKindCount)
			? UsageKind(kind)
			: UsageKind::File;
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

	[[nodiscard]] const Copy *copy(not_null<const HistoryItem*> item) const;
	[[nodiscard]] const Record *record(not_null<const HistoryItem*> item);
	void removeVersion(not_null<const HistoryItem*> item, int index);
	[[nodiscard]] const Saving::Settings &settings() const;

	[[nodiscard]] std::vector<ChatUsage> usage();
	void clearUsage(PeerId peer, const std::vector<UsageKind> &kinds);
	[[nodiscard]] std::vector<const Record*> deletedIn(PeerId peer);
	void clearDeleted(PeerId peer);
	[[nodiscard]] HistoryItem *findCopy(PeerId peer, MsgId original) const;

private:
	void readIndex();
	void writeIndex();
	[[nodiscard]] Chat &chat(PeerId peer);
	void load(PeerId peer, Chat &chat);
	void changed(PeerId peer);
	void save();
	void cleanup();
	void forget(PeerId peer, MsgId original);

	[[nodiscard]] HistoryItem *createCopy(
		not_null<History*> history,
		const Record &record,
		PhotoData *photo,
		DocumentData *document);
	[[nodiscard]] Storage::Cache::Database &media();
	void storeMedia(PeerId peer, MsgId id, Data::Media *media);
	void stored(
		PeerId peer,
		MsgId id,
		Storage::Cache::Key key,
		Storage::Cache::Database::TaggedValue &&value);
	void dropStored(Record &record);
	void restoreCopy(not_null<History*> history, const Record &record);
	void restored(PeerId peer, MsgId id);
	void removeMedia(PeerId peer, Record &record);

	const not_null<Main::Session*> _session;
	const QString _folder;
	const MTP::AuthKeyPtr _key;
	rpl::variable<Saving::Settings> _settings;
	base::flat_map<PeerId, Chat> _chats;
	base::flat_map<not_null<const HistoryItem*>, Copy> _copies;
	std::optional<Storage::DatabasePointer> _media;
	base::flat_map<PeerId, TimeId> _cleared;
	base::flat_set<PeerId> _dirty;
	bool _indexDirty = false;
	base::Timer _saveTimer;
	base::Timer _cleanupTimer;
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

State::State(not_null<Main::Session*> session)
: _session(session)
, _folder(Folder(&session->account()))
, _key(session->local().peekLegacyLocalKey())
, _settings(Saving::Value(session))
, _saveTimer([=] { save(); })
, _cleanupTimer([=] { cleanup(); }) {
	readIndex();
	_session->data().itemRemoved(
	) | rpl::on_next([=](not_null<const HistoryItem*> item) {
		_copies.remove(item);
	}, _lifetime);
	_cleanupTimer.callOnce(kCleanupDelay);
}

State::~State() {
	if (_saveTimer.isActive()) {
		save();
	}
}

const Saving::Settings &State::settings() const {
	return _settings.current();
}

void State::readIndex() {
	if (!_key) {
		return;
	}
	auto file = FileReadDescriptor();
	if (!ReadEncryptedFile(file, kIndexName, _folder, _key)) {
		return;
	}
	auto version = quint32();
	auto count = quint32();
	file.stream >> version >> count;
	if (version != kIndexVersion || file.stream.status() != QDataStream::Ok) {
		return;
	}
	for (auto i = quint32(); i != count; ++i) {
		auto peer = quint64();
		auto key = quint64();
		file.stream >> peer >> key;
		if (file.stream.status() != QDataStream::Ok) {
			LOG(("TGHub Error: Could not read the message history index."));
			return;
		}
		_chats[DeserializePeerId(peer)].file = key;
	}
}

void State::writeIndex() {
	_indexDirty = false;
	auto count = quint32();
	for (const auto &[peer, chat] : _chats) {
		if (chat.file) {
			++count;
		}
	}
	auto data = EncryptedDescriptor(8 + count * 16);
	data.stream << kIndexVersion << count;
	for (const auto &[peer, chat] : _chats) {
		if (chat.file) {
			data.stream
				<< quint64(SerializePeerId(peer))
				<< quint64(chat.file);
		}
	}
	auto file = FileWriteDescriptor(kIndexName, _folder);
	file.writeEncrypted(data, _key);
}

Chat &State::chat(PeerId peer) {
	auto &result = _chats[peer];
	if (!result.loaded) {
		load(peer, result);
	}
	return result;
}

void State::load(PeerId peer, Chat &chat) {
	chat.loaded = true;
	if (!chat.file || !_key) {
		return;
	}
	auto file = FileReadDescriptor();
	if (!ReadEncryptedFile(file, chat.file, _folder, _key)) {
		LOG(("TGHub Error: Could not read saved messages of a chat."));
		return;
	}
	auto version = quint32();
	auto count = quint32();
	file.stream >> version >> count;
	if (!version || version > kChatVersion) {
		return;
	}
	for (auto i = quint32(); i != count; ++i) {
		auto record = ReadRecord(file.stream, version);
		if (!record) {
			LOG(("TGHub Error: Bad saved message record."));
			return;
		}
		const auto id = record->id;
		chat.records.emplace(id, std::move(*record));
	}
}

void State::changed(PeerId peer) {
	_dirty.emplace(peer);
	_saveTimer.callOnce(kSaveDelay);
}

void State::save() {
	_saveTimer.cancel();
	if (!_key) {
		return;
	}
	for (const auto peer : base::take(_dirty)) {
		const auto i = _chats.find(peer);
		if (i == end(_chats)) {
			continue;
		}
		auto &chat = i->second;
		if (chat.records.empty()) {
			if (chat.file) {
				ClearKey(base::take(chat.file), _folder);
				_indexDirty = true;
			}
			continue;
		}
		if (!chat.file) {
			chat.file = GenerateKey(_folder);
			_indexDirty = true;
		}
		auto data = EncryptedDescriptor();
		data.stream << kChatVersion << quint32(chat.records.size());
		for (const auto &[id, record] : chat.records) {
			WriteRecord(data.stream, record);
		}
		auto file = FileWriteDescriptor(chat.file, _folder);
		file.writeEncrypted(data, _key);
	}
	if (_indexDirty) {
		writeIndex();
	}
}

void State::cleanup() {
	_cleanupTimer.callOnce(kCleanupPeriod);
	const auto &settings = this->settings();
	const auto now = base::unixtime::now();
	for (auto &[peer, chat] : _chats) {
		const auto days = settings.retention(Saving::KindOf(
			_session->data().peer(peer)));
		if (!days) {
			continue;
		} else if (!chat.loaded) {
			load(peer, chat);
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
	i->second.records.erase(j);
	changed(peer);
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
		const Record &record,
		PhotoData *photo,
		DocumentData *document) {
	auto flags = MessageFlag::HistoryEntry
		| MessageFlag::Local
		| MessageFlag::HasFromId;
	if (record.flags & RecordFlag::Out) {
		flags |= MessageFlag::Outgoing;
	}
	if (record.flags & RecordFlag::Post) {
		flags |= MessageFlag::Post;
	}
	if (!record.postAuthor.isEmpty()) {
		flags |= MessageFlag::HasPostAuthor;
	}
	const auto replyTo = record.replyTo
		? record.replyTo
		: record.topicRootId;
	if (replyTo) {
		flags |= MessageFlag::HasReplyInfo;
	}
	auto fields = HistoryItemCommonFields{
		.id = _session->data().nextLocalMessageId(),
		.flags = flags,
		.from = record.from,
		.replyTo = FullReplyTo{
			.messageId = replyTo
				? FullMsgId(history->peer->id, replyTo)
				: FullMsgId(),
			.topicRootId = record.topicRootId,
		},
		.date = record.date,
		.postAuthor = record.postAuthor,
		.groupedId = record.groupedId ? (record.groupedId ^ kGroupSalt) : 0,
	};
	auto text = record.text;
	if (record.flags & RecordFlag::MediaRemoved) {
		auto removed = TextWithEntities{ Text(Phrase::MediaRemoved) };
		removed.entities.push_back(
			EntityInText(EntityType::Italic, 0, removed.text.size()));
		if (!text.text.isEmpty()) {
			removed.append(u"\n"_q).append(text);
		}
		text = std::move(removed);
		photo = nullptr;
		document = nullptr;
	}
	const auto result = photo
		? history->makeMessage(
			std::move(fields),
			not_null<PhotoData*>(photo),
			text)
		: document
		? history->makeMessage(
			std::move(fields),
			not_null<DocumentData*>(document),
			text)
		: history->makeMessage(
			std::move(fields),
			text,
			MTP_messageMediaEmpty());
	_copies.emplace(result, Copy{
		.peer = history->peer->id,
		.original = record.id,
	});
	return result;
}

void State::deleted(
		const std::vector<not_null<HistoryItem*>> &items,
		bool byMe,
		bool burned) {
	const auto now = base::unixtime::now();
	auto histories = base::flat_set<not_null<History*>>();
	for (const auto &item : items) {
		const auto history = item->history();
		const auto peer = history->peer;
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
			|| !Saving::SavesDeleted(peer)) {
			continue;
		} else if (const auto i = _cleared.find(peer->id)
			; i != end(_cleared) && i->second + kClearedSuppress > now) {
			continue;
		}
		if (const auto known = record(item); known && known->deleted) {
			continue;
		}
		const auto &settings = this->settings();
		const auto formatting = (settings.flags & Saving::Flag::Formatting);
		const auto withMedia = Saving::SavesMedia(peer);
		auto &chat = this->chat(peer->id);
		auto &record = chat.records[item->id];
		record.id = item->id;
		record.date = item->date();
		record.changed = now;
		record.deleted = now;
		record.from = item->from()->id;
		record.flags = (item->out() ? RecordFlag::Out : 0)
			| (item->isPost() ? RecordFlag::Post : 0)
			| (burned ? RecordFlag::Burned : 0);
		record.text = DescribedText(item, formatting);
		record.replyTo = item->replyToId();
		record.topicRootId = item->topicRootId();
		if (const auto signature = item->Get<HistoryMessageSigned>()) {
			record.postAuthor = signature->author;
		}
		record.groupedId = item->groupId().raw();
		const auto media = item->media();
		record.media = withMedia ? SerializeMedia(media) : QByteArray();
		record.kind = record.media.isEmpty()
			? UsageKind::Text
			: KindOf(media);
		changed(peer->id);
		if (!record.media.isEmpty()) {
			storeMedia(peer->id, item->id, media);
		}

		if (!findCopy(peer->id, item->id)) {
			const auto photo = (withMedia && media) ? media->photo() : nullptr;
			const auto document = (withMedia && media)
				? media->document()
				: nullptr;
			if (!withMedia && media && (media->photo() || media->document())
				&& record.text.text.isEmpty()) {
				record.text = media->notificationText();
			}
			[[maybe_unused]] const auto copy = createCopy(
				history,
				record,
				photo,
				document);
			histories.emplace(history);
		}
	}
	for (const auto &history : histories) {
		history->checkLocalMessages();
	}
}

void State::cleared(not_null<History*> history) {
	const auto peer = history->peer->id;
	_cleared[peer] = base::unixtime::now();
	auto &chat = this->chat(peer);
	if (chat.records.empty()) {
		return;
	}
	for (auto &[id, record] : chat.records) {
		dropStored(record);
	}
	chat.records.clear();
	changed(peer);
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
	const auto formatting = (settings().flags & Saving::Flag::Formatting);
	auto &chat = this->chat(peer->id);
	auto &record = chat.records[item->id];
	const auto edited = item->Get<HistoryMessageEdited>();
	record.id = item->id;
	record.date = item->date();
	record.from = item->from()->id;
	record.changed = base::unixtime::now();
	record.versions.push_back({
		.text = DescribedText(item, formatting),
		.date = edited ? edited->date : item->date(),
		.replaced = record.changed,
	});
	changed(peer->id);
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
	chat.restored = true;
	for (const auto &[id, record] : chat.records) {
		if (!record.deleted || findCopy(peer, id)) {
			continue;
		} else if (record.stored.empty()) {
			restoreCopy(history, record);
			continue;
		}
		// The bytes go back to the cache before the copy asks for them.
		const auto weak = base::make_weak(this);
		const auto left = std::make_shared<int>(int(record.stored.size()));
		const auto done = [=] {
			crl::on_main(weak, [=] {
				if (!--*left) {
					restored(peer, id);
				}
			});
		};
		for (const auto &stored : record.stored) {
			const auto key = stored.key;
			media().getWithTag(key, [=](
					Storage::Cache::Database::TaggedValue &&value) {
				if (value.bytes.isEmpty()) {
					done();
					return;
				}
				crl::on_main(weak, [=, value = std::move(value)]() mutable {
					_session->data().cache().putIfEmpty(
						key,
						std::move(value),
						[=](Storage::Cache::Error) { done(); });
				});
			});
		}
	}
}

void State::restoreCopy(not_null<History*> history, const Record &record) {
	const auto media = (record.flags & RecordFlag::MediaRemoved)
		? ReadMedia()
		: DeserializeMedia(_session, record.media);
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
	restoreCopy(history, i->second);
	history->checkLocalMessages();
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

void State::storeMedia(PeerId peer, MsgId id, Data::Media *media) {
	const auto weak = base::make_weak(this);
	for (const auto &key : CacheKeys(media)) {
		_session->data().cache().getWithTag(key, [=](
				Storage::Cache::Database::TaggedValue &&value) {
			if (value.bytes.isEmpty()) {
				return;
			}
			crl::on_main(weak, [=, value = std::move(value)]() mutable {
				stored(peer, id, key, std::move(value));
			});
		});
	}
}

void State::stored(
		PeerId peer,
		MsgId id,
		Storage::Cache::Key key,
		Storage::Cache::Database::TaggedValue &&value) {
	auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records)
		|| !i->second.deleted
		|| (i->second.flags & RecordFlag::MediaRemoved)
		|| ranges::contains(i->second.stored, key, &Stored::key)) {
		return;
	}
	i->second.stored.push_back({ key, value.bytes.size() });
	media().put(key, std::move(value));
	changed(peer);
}

void State::dropStored(Record &record) {
	for (const auto &stored : base::take(record.stored)) {
		media().remove(stored.key);
	}
}

void State::removeMedia(PeerId peer, Record &record) {
	if (record.media.isEmpty()) {
		return;
	}
	dropStored(record);
	record.media = QByteArray();
	record.flags |= RecordFlag::MediaRemoved;
	changed(peer);
	if (const auto copy = findCopy(peer, record.id)) {
		_copies.remove(copy);
		const auto history = copy->history();
		copy->destroy();
		restoreCopy(history, record);
		history->checkLocalMessages();
	}
}

std::vector<ChatUsage> State::usage() {
	auto result = std::vector<ChatUsage>();
	for (auto &[peer, chat] : _chats) {
		if (!chat.loaded) {
			load(peer, chat);
		}
		auto entry = ChatUsage{ .peer = peer };
		for (const auto &[id, record] : chat.records) {
			for (const auto &stored : record.stored) {
				entry.sizes[int(record.kind)] += stored.size;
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

void State::clearUsage(PeerId peer, const std::vector<UsageKind> &kinds) {
	const auto text = ranges::contains(kinds, UsageKind::Text);
	auto peers = std::vector<PeerId>();
	for (const auto &[id, chat] : _chats) {
		if (!peer || id == peer) {
			peers.push_back(id);
		}
	}
	for (const auto id : peers) {
		auto &chat = this->chat(id);
		auto forgotten = std::vector<MsgId>();
		for (auto &[msgId, record] : chat.records) {
			if (text) {
				forgotten.push_back(msgId);
			} else if (ranges::contains(kinds, record.kind)) {
				removeMedia(id, record);
			}
		}
		for (const auto msgId : forgotten) {
			forget(id, msgId);
		}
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

void State::clearDeleted(PeerId peer) {
	auto forgotten = std::vector<MsgId>();
	for (const auto &[id, record] : chat(peer).records) {
		if (record.deleted) {
			forgotten.push_back(id);
		}
	}
	for (const auto id : forgotten) {
		forget(peer, id);
	}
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
	versions.erase(begin(versions) + index);
	if (versions.empty() && !i->second.deleted) {
		records.erase(i);
	}
	changed(peer);
}

void ShowVersions(
	std::shared_ptr<Ui::Show> show,
	not_null<const HistoryItem*> item);

void ShowDeleted(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

[[nodiscard]] QString DeletedLabel(const Saving::Settings &settings) {
	const auto &label = settings.deletedLabel;
	if (label.isEmpty()) {
		return QString();
	} else if (settings.flags & Saving::Flag::Icons) {
		return label;
	}
	const auto emoji = {
		QString::fromUtf8("\xF0\x9F\xA7\xB9"),
		QString::fromUtf8("\xF0\x9F\x97\x91"),
		QString::fromUtf8("\xE2\x9C\x96"),
		QString::fromUtf8(
			"\xF0\x9F\x91\x81\xE2\x80\x8D\xF0\x9F\x97\xA8"),
	};
	return ranges::contains(emoji, label) ? Text(Phrase::Deleted) : label;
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
			|| !Saving::SavesDeleted(item->history()->peer)) {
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

QString DateLabel(not_null<const HistoryItem*> item, bool edited) {
	const auto state = Lookup(item);
	if (!state) {
		return QString();
	}
	const auto &settings = state->settings();
	const auto editedLabel = settings.editedLabel.isEmpty()
		? tr::lng_edited(tr::now)
		: settings.editedLabel;
	const auto icons = (settings.flags & Saving::Flag::Icons) != 0;
	const auto burnedLabel = icons
		? QString::fromUtf8("\xF0\x9F\x94\xA5") // Fire.
		: Text(Phrase::Burned);
	auto result = QStringList();
	if (!state->copy(item)) {
		if (edited && !settings.editedLabel.isEmpty()) {
			result.push_back(settings.editedLabel);
		} else if (edited && HoldsSelfDestruct(item)) {
			result.push_back(editedLabel);
		}
		if (HoldsSelfDestruct(item) && !item->isUnreadMedia()) {
			result.push_back(burnedLabel);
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
	} else if (const auto deleted = DeletedLabel(settings)
		; !deleted.isEmpty()) {
		result.push_back(deleted);
	}
	return result.join(QChar(' '));
}

TranslucentScope::TranslucentScope(
		QPainter &p,
		not_null<const HistoryItem*> item) {
	const auto state = Lookup(item);
	if (state
		&& (state->settings().flags & Saving::Flag::Translucent)
		&& state->copy(item)) {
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

void AddMessageActions(
		not_null<Ui::PopupMenu*> menu,
		HistoryItem *item,
		std::shared_ptr<Ui::Show> show) {
	const auto state = item ? Lookup(item) : nullptr;
	if (!state) {
		return;
	}
	const auto id = item->fullId();
	const auto session = &item->history()->session();
	const auto record = state->record(item);
	if (record && !record->versions.empty()) {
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

void AddChatActions(
		const Ui::Menu::MenuCallback &addAction,
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	const auto state = Lookup(&peer->session());
	if (!state || state->deletedIn(peer->id).empty()) {
		return;
	}
	addAction(Text(Phrase::DeletedMessages), [=] {
		ShowDeleted(controller, peer);
	}, &st::menuIconArchive);
}

std::vector<ChatUsage> CollectUsage(not_null<Main::Session*> session) {
	const auto state = Lookup(session);
	return state ? state->usage() : std::vector<ChatUsage>();
}

void ClearUsage(
		not_null<Main::Session*> session,
		PeerId peer,
		const std::vector<UsageKind> &kinds) {
	if (const auto state = Lookup(session)) {
		state->clearUsage(peer, kinds);
	}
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
			box->uiShow()->show(Ui::MakeConfirmBox({
				.text = Value(Phrase::ClearDeletedSure),
				.confirmed = [=](Fn<void()> close) {
					if (const auto state = Lookup(session)) {
						state->clearDeleted(peerId);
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

void ShowVersions(
		std::shared_ptr<Ui::Show> show,
		not_null<const HistoryItem*> item) {
	const auto session = &item->history()->session();
	const auto id = item->fullId();
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(Value(Phrase::EditHistory));
		box->setWidth(st::boxWideWidth);
		const auto item = session->data().message(id);
		const auto state = Lookup(session);
		const auto record = (item && state) ? state->record(item) : nullptr;
		if (!record) {
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
			return;
		}
		const auto content = box->verticalLayout();
		const auto addVersion = [&](
				const TextWithEntities &text,
				TimeId date,
				int index) {
			Ui::AddSubsectionTitle(
				content,
				rpl::single(langDateTimeFull(base::unixtime::parse(date))));
			const auto label = content->add(
				object_ptr<Ui::FlatLabel>(
					content,
					rpl::single(text),
					st::boxLabel),
				st::boxRowPadding);
			label->setSelectable(true);
			const auto buttons = content->add(
				object_ptr<Ui::VerticalLayout>(content),
				st::boxRowPadding);
			const auto copy = buttons->add(object_ptr<Ui::LinkButton>(
				buttons,
				tr::lng_context_copy_text(tr::now)));
			copy->setClickedCallback([=] {
				TextUtilities::SetClipboardText(TextForMimeData::Rich(
					base::duplicate(text)));
				show->showToast(tr::lng_text_copied(tr::now));
			});
			if (index >= 0) {
				const auto remove = buttons->add(object_ptr<Ui::LinkButton>(
					buttons,
					tr::lng_context_delete_msg(tr::now)));
				remove->setClickedCallback([=] {
					if (const auto item = session->data().message(id)) {
						if (const auto state = Lookup(session)) {
							state->removeVersion(item, index);
						}
					}
					box->closeBox();
				});
			}
			Ui::AddSkip(content);
		};
		const auto &versions = record->versions;
		for (auto i = 0; i != int(versions.size()); ++i) {
			addVersion(versions[i].text, versions[i].date, i);
		}
		const auto edited = item->Get<HistoryMessageEdited>();
		addVersion(
			item->originalText(),
			edited ? edited->date : (versions.empty()
				? item->date()
				: versions.back().replaced),
			-1);
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

} // namespace
} // namespace TGHub::MessageHistory
