/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/timer.h"
#include "base/weak_ptr.h"
#include "media/streaming/media_streaming_loader.h"
#include "storage/storage_account.h"
#include "storage/storage_databases.h"
#include "tghub/tghub_archive_files.h"
#include "tghub/tghub_message_history.h"
#include "tghub/tghub_message_record.h"

class PhotoData;

namespace Data {
class Media;
} // namespace Data

// The archive of tghub_message_history.h, for its own files only. What
// TGHub Sync brings and asks for is in tghub_sync_history.cpp.
namespace TGHub::MessageHistory {

// A downloaded file is kept in chunks of this size.
inline constexpr auto kFileChunk = int64(64)
	* Media::Streaming::Loader::kPartSize;

struct Chat {
	Storage::FileKey file = 0;
	// Known from the loaded chat, kept in the index.
	std::optional<Saving::Kind> kind;
	TimeId changed = 0; // In the index: when the file was last written.
	bool gone = false; // In the index: some are hidden, see Record::gone.
	bool leaves = false; // In the index: see State::syncForget, not done yet.
	bool loaded = false;
	// The file is there but can't be read now. Nothing may be written over
	// it, "records" are only those that were saved since.
	bool unread = false;
	bool restored = false;
	base::flat_map<MsgId, Record> records;
	base::flat_set<Hidden> hidden;
};

struct Copy {
	PeerId peer = 0;
	MsgId original = 0;
};

struct ReadMedia {
	PhotoData *photo = nullptr;
	DocumentData *document = nullptr;

	explicit operator bool() const {
		return photo || document;
	}
};

struct ShownMedia {
	enum class Instead {
		Nothing,
		Removed,
		OnServer, // Of TGHub Sync, can be downloaded.
		Elsewhere, // Only on another device.
	};
	ReadMedia media;
	Instead instead = Instead::Nothing;
	bool spoiler = false;
};

struct FileCopy {
	PeerId peer = 0;
	MsgId id = 0;
	DocumentId document = 0;
	QString path;
	int64 size = 0;
	UsageKind kind = UsageKind::File;
	TimeId version = 0;
};

// Our TGHub Sync client, while this device is connected to a server.
class SyncPort {
public:
	virtual ~SyncPort() = default;

	// Safe with the engine once "taken" is called.
	virtual void record(Sync::Body &&body, Fn<void()> taken = nullptr) = 0;

	// The whole file is here. False if this device uploads nothing now.
	virtual bool upload(const Sync::Target &target, bool again) = 0;
	virtual void download(const Sync::File &file) = 0;
	[[nodiscard]] virtual bool downloadsItself() const = 0;

	// After a shorter term came from another device nothing is deleted for
	// some days: that may have been a stolen one.
	[[nodiscard]] virtual bool holdsCleanup() const = 0;

	// Something that couldn't be read before is here now.
	virtual void archiveRead() = 0;

};

enum class EraseWhere {
	Here,
	Everywhere,
};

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
	void replaceForeign(PeerId peer, Record &record, Version &version);
	void passCleared(not_null<History*> history);
	void copyRemoved(not_null<const HistoryItem*> item);
	[[nodiscard]] HistoryItem *rowCopy(
		PeerId peer,
		MsgId topicRootId,
		HistoryItem *last);

	[[nodiscard]] const Copy *copy(not_null<const HistoryItem*> item) const;
	[[nodiscard]] const Record *record(not_null<const HistoryItem*> item);
	void removeVersion(
		not_null<const HistoryItem*> item,
		TimeId replaced,
		EraseWhere where = EraseWhere::Here);
	[[nodiscard]] const Saving::Settings &settings() const;

	[[nodiscard]] std::vector<ChatUsage> usage();
	// False if some of it can't be read now and stays.
	bool clearUsage(
		PeerId peer,
		const std::vector<UsageKind> &kinds,
		EraseWhere where = EraseWhere::Here);
	[[nodiscard]] std::vector<const Record*> deletedIn(PeerId peer);
	bool clearDeleted(PeerId peer, EraseWhere where = EraseWhere::Here);
	[[nodiscard]] HistoryItem *findCopy(PeerId peer, MsgId original) const;

	void putBack(const Record &record, Fn<void()> done);
	// The media of the message or of a version can be shown from what we
	// keep, without the server.
	[[nodiscard]] bool mediaKept(
		const Record &record,
		TimeId version,
		PhotoData *photo,
		DocumentData *document) const;
	[[nodiscard]] ShownMedia shownMedia(const Record &record);
	[[nodiscard]] ShownMedia shownMedia(
		const Record &record,
		const Version &version);
	void registerFiles(PeerId peer, const Record &record);
	[[nodiscard]] auto fileLoader(not_null<const DocumentData*> document)
	-> std::unique_ptr<Media::Streaming::Loader>;
	void readChunk(Storage::Cache::Key key, FnMut<void(QByteArray&&)> done);

	// TGHub Sync.

	void setSync(SyncPort *port);
	[[nodiscard]] bool synced() const;
	void sentWithDate(not_null<const HistoryItem*> item, TimeId date);
	[[nodiscard]] bool fromSync(not_null<const DocumentData*> document) const;

	// Each of them may come twice. What they change is shown and is on the
	// disk after syncApplied(), false if it couldn't be written.
	void syncMerged(const Sync::Body &body);
	void syncErased(const Sync::Body &body);
	void syncReturned(const Sync::Body &body);
	void syncHidden(const Sync::MsgKey &key);
	void syncGone(const Sync::Lost &what, const QStringList &by);

	// What only a disconnected device had is hidden without a term, also when
	// this device isn't connected any more. The person decides.
	struct Gone {
		PeerId peer = 0;
		TimeId date = 0;
		QString text;
		QStringList by; // Hidden after these were disconnected.
	};
	[[nodiscard]] std::vector<Gone> syncListGone();
	void syncTakeBack();
	void syncDropGone();
	void syncFileFailed(const Sync::Target &target, bool gone);
	void syncFilePassed(const Sync::Target &target); // The engine has it.
	[[nodiscard]] bool syncApplied();

	// The file, by pieces of kFileChunk, before syncApplied().
	void syncDownloaded(
		const Sync::File &file,
		Fn<QByteArray(int64 offset, int length)> read,
		Fn<void(bool)> done);

	// What this device has saved itself since then, a chat after another, to
	// be passed in portions. Without a version: the copy.
	struct Own {
		MsgId id = 0;
		TimeId version = 0;
	};
	[[nodiscard]] std::vector<PeerId> syncChats(TimeId since) const;
	[[nodiscard]] std::vector<Own> syncOwn(PeerId peer, TimeId since);
	void syncPass(PeerId peer, Own own);

	// Not connected any more: what is here belongs to this device alone. What
	// the others had erased is deleted at once, or shown again.
	bool syncForget(bool drop); // False if it couldn't be written.

	// It has ended and the person didn't want that: perhaps a stolen device
	// did it. Nothing is deleted then, also not by age, until the person has
	// confirmed the terms.
	void syncEnded();
	void syncBegan();
	void pauseCleanup();
	void confirmTerms();
	[[nodiscard]] bool cleanupPaused() const;
	[[nodiscard]] int syncCountErased();

	// Not everything that is saved could be read.
	[[nodiscard]] bool hasUnread() const;

	// Zero if there is no whole file here to be uploaded, or it is on the
	// server and the server hasn't lost it (again).
	[[nodiscard]] int64 syncFileSize(
		const Sync::Target &target,
		bool again = false);
	void syncFileRead(
		const Sync::Target &target,
		int64 offset,
		int length,
		Fn<void(std::optional<QByteArray>)> done);

	// Pressed "On the Sync server" on a copy or a version. False if there is
	// nothing to ask for.
	bool syncDownload(PeerId peer, MsgId id, TimeId version);

private:
	enum class Erasing {
		Hide,
		Return,
		Delete,
	};
	struct Found {
		Chat *chat = nullptr;
		PeerId peer = 0;
		Record *record = nullptr;
		Version *version = nullptr;
	};

	enum IndexFlag : quint32 {
		CleanupPaused = (1U << 0),
		SyncEnded = (1U << 1),
	};

	bool readIndex(); // False if it is there, but can't be read.
	bool writeIndex(bool sync = false);
	[[nodiscard]] Chat &chat(PeerId peer);
	void load(PeerId peer, Chat &chat);
	[[nodiscard]] bool read(PeerId peer, const Chat &from, Chat &to);
	[[nodiscard]] std::vector<PeerId> readUnread();
	void readAgain();
	void readLater();
	void writeLater();
	void setIndexFlags(quint32 flags);
	void changed(PeerId peer);
	void noteKind(not_null<PeerData*> peer);
	// Nothing if the chat isn't loaded and never was.
	[[nodiscard]] std::optional<Saving::Kind> kindOf(
		PeerId peer,
		const Chat &chat) const;
	bool save(bool sync = false);
	void cleanup();
	void forget(PeerId peer, MsgId original);

	[[nodiscard]] HistoryItem *createCopy(
		not_null<History*> history,
		const Record &record);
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
	template <typename Predicate>
	bool dropStoredIf(Record &record, Predicate &&predicate);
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
	void originalRemoved(not_null<const HistoryItem*> item);
	void refreshRow(not_null<History*> history, MsgId topicRootId);
	void replaceCopy(PeerId peer, const Record &record);
	void destroyCopy(PeerId peer, MsgId original);
	void eraseVersion(PeerId peer, MsgId id, TimeId replaced);

	// TGHub Sync.

	[[nodiscard]] bool travels(PeerId peer) const;
	[[nodiscard]] TimeId serverDate(not_null<const HistoryItem*> item) const;
	[[nodiscard]] bool showsNow(PeerId peer, const Record &record) const;
	void fillAbout(Record &record);
	void fillForwards(PeerId peer, Record &record);
	void leaveSync(PeerId peer, Chat &chat, bool drop);
	[[nodiscard]] Chat *syncChat(PeerId peer);
	// Other devices are told only of what is on the disk here: the engine
	// doesn't repeat to this device what comes from it.
	void passSaved(Fn<void()> pass);
	void passCopy(PeerId peer, MsgId id);
	void passVersion(PeerId peer, MsgId id, TimeId replaced);
	void passFile(PeerId peer, MsgId id, TimeId version);
	void passErased(PeerId peer, std::vector<Sync::MsgId> ids, bool all);
	void hideHere(PeerId peer, const Record &record);
	void copyCame(const Sync::Copy &copy);
	void versionCame(const Sync::Version &version);
	void fileCame(const Sync::File &file);
	void filesWent(const std::vector<Sync::Id> &blobs);
	void erase(const Sync::Body &body, Erasing how);
	void eraseCopy(PeerId peer, Record &record, Erasing how);
	void dropCopyPart(PeerId peer, Record &record);
	void goneTouched(const Found &found);
	[[nodiscard]] std::vector<PeerId> chatsWithGone() const;
	[[nodiscard]] Found find(const Sync::MsgKey &key);
	[[nodiscard]] Found find(const Sync::Target &target);
	[[nodiscard]] static std::optional<Sync::Target> TargetOf(
		PeerId peer,
		const Record &record,
		const Version *version);
	void touch(PeerId peer, MsgId id);
	[[nodiscard]] DocumentData *syncDocument(
		DocumentId id,
		TimeId date,
		const Sync::Media &about,
		int64 size);
	void loadSyncPhotos(const Record &record, Fn<void()> done);
	[[nodiscard]] std::vector<Stored> syncFileParts(const Found &found);

	// Photos and voice messages, without being asked to.
	[[nodiscard]] bool downloadsItself(const Found &found);
	void downloadFirst(PeerId peer);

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
	std::vector<Fn<void()>> _afterSave;
	bool _indexDirty = false;
	base::Timer _saveTimer;
	base::Timer _cleanupTimer;
	base::Timer _readTimer;
	crl::time _readDelay = 0;
	bool _indexUnread = false; // As Chat::unread, then all of them are.
	std::vector<QString> _laterRead; // Removed when all of it is saved.
	bool _laterUnread = false; // Some of these files couldn't be read.
	bool _allLeave = false; // Chat::leaves of those not known yet.
	quint32 _indexFlags = 0;

	SyncPort *_sync = nullptr;
	// Telegram goes on with the local date of a message just sent.
	base::flat_map<FullMsgId, TimeId> _sentDates;
	base::flat_set<std::pair<PeerId, MsgId>> _touched;
	bool _syncUnread = false; // Something came for what can't be read.
	PeerId _downloadsFirst = 0;
	base::flat_map<Sync::Id, int> _shortReads;
	base::flat_map<DocumentId, not_null<DocumentData*>> _syncDocuments;
	base::flat_map<PhotoId, not_null<PhotoData*>> _syncPhotos;
	Storage::Cache::Key _lastReadKey;
	QByteArray _lastRead;

	rpl::lifetime _lifetime;

};

[[nodiscard]] State *Lookup(not_null<Main::Session*> session);
[[nodiscard]] State *Lookup(not_null<const HistoryItem*> item);

// Nothing if it can't be read.
[[nodiscard]] ReadMedia DeserializeMedia(
	not_null<Main::Session*> session,
	const QByteArray &media);
[[nodiscard]] UsageKind KindOf(Data::Media *media);
[[nodiscard]] std::optional<Storage::Cache::Key> MainKey(
	PhotoData *photo,
	DocumentData *document);
[[nodiscard]] Storage::Cache::Key ChunkKey(DocumentId document, int index);

[[nodiscard]] std::optional<Sync::Media> AboutMedia(Data::Media *media);
[[nodiscard]] std::optional<Sync::Media> AboutMedia(
	const ReadMedia &media,
	bool spoiler);

template <typename Predicate>
bool State::dropStoredIf(Record &record, Predicate &&predicate) {
	auto removed = std::vector<Stored>();
	auto left = std::vector<Stored>();
	for (const auto &entry : record.stored) {
		(predicate(entry) ? removed : left).push_back(entry);
	}
	if (removed.empty()) {
		return false;
	}
	record.stored = std::move(left);
	release(removed);
	return true;
}

} // namespace TGHub::MessageHistory
