/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_msg_id.h"
#include "storage/cache/storage_cache_types.h"
#include "tghub/tghub_message_kinds.h"
#include "tghub/tghub_sync_types.h"

#include <QtCore/QDataStream>

// What is kept of one message and how it looks on the disk. Without the
// application, so that tests can read what older versions have written.
namespace TGHub::MessageHistory {

inline constexpr auto kChatVersion = quint32(7);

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

	// Since version 5, for TGHub Sync (docs/spec/sync-clients.md).

	// The copy came from another device, this one hasn't saved it itself.
	Foreign = (1U << 7),
	// Deleted by me with "Keep for me".
	KeptByMe = (1U << 8),
	NoForwards = (1U << 9),
	// The media had a timer or could be viewed once.
	SelfDestruct = (1U << 10),
	// Erased on another device: not shown, deleted when the engine says so.
	Erased = (1U << 11),
	// It isn't there only because I cleared the chat on another device.
	OwnCleared = (1U << 12),
	// The media was erased on another device, as Erased.
	MediaErased = (1U << 13),
	// The media was removed on this device only and must not come back.
	MediaHidden = (1U << 14),
	// To be passed to the engine once more.
	Repeat = (1U << 15),
	// Burned: opened on another device, which says neither that the sender
	// was told nor that the message was deleted.
	BurnedOpened = (1U << 16),
	// "media" is the picture or the file of a link preview: kept for this
	// device, but it isn't the media of the message.
	OfPreview = (1U << 17),
	// Only the file came from a disconnected device: as "gone", but the
	// message stays.
	FileGone = (1U << 18),
	// The file is to be passed to the engine once more.
	FileRepeat = (1U << 19),
	// Written before NoForwards: whether it was allowed isn't known, so it
	// counts as forbidden until the chat tells.
	ForwardsUnknown = (1U << 20),
};

enum VersionFlag : quint32 {
	VersionForeign = (1U << 0),
	VersionErased = (1U << 1),
	VersionMediaErased = (1U << 2),
	VersionMediaHidden = (1U << 3),
	VersionRepeat = (1U << 4),
	// Not an edit: the copy had this text here until another device came
	// with a different one. Only of this device, never passed on.
	VersionOther = (1U << 5),
	VersionOfPreview = (1U << 6), // As OfPreview.
	VersionFileGone = (1U << 7), // As FileGone.
	VersionFileRepeat = (1U << 8), // As FileRepeat.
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

	friend inline bool operator==(const Stored&, const Stored&) = default;
};

// The file came from TGHub Sync, not from Telegram: Telegram's files have
// positive ids.
inline constexpr auto kFromSync = uint64(1) << 63;
[[nodiscard]] bool IsFromSync(const Stored &stored);

struct SavedReaction {
	QString emoji;
	uint64 custom = 0;
	int count = 0;

	friend inline bool operator==(
		const SavedReaction&,
		const SavedReaction&) = default;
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

	friend inline bool operator==(const Forward&, const Forward&) = default;
};

struct Version {
	TextWithEntities text;
	TimeId date = 0;
	// When this version was replaced. Files of the version go by it, so it
	// isn't the same for two versions of a message.
	TimeId replaced = 0;
	QByteArray media;
	UsageKind kind = UsageKind::Text;
	bool mediaRemoved = false;
	std::vector<SavedReaction> reactions;

	// Since version 5.
	quint32 flags = 0; // VersionFlag.
	QString described;
	std::optional<Sync::Media> about;
	std::optional<Sync::File> file; // On the server of TGHub Sync.
	// Only a disconnected device had it: not shown, and kept until the person
	// brings it back or deletes it.
	TimeId gone = 0;

	// Since version 7. The names of the devices, one of which had it.
	QStringList goneBy;

	friend inline bool operator==(const Version&, const Version&) = default;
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

	// Since version 5.

	// The date Telegram gave the message, if it isn't "date": a message just
	// sent has a local one here. Zero if they are the same.
	TimeId serverDate = 0;
	// A poll, a place, a contact and the like in words. Older versions have
	// it in the text.
	QString described;
	// What the media is. Older versions have only "media".
	std::optional<Sync::Media> about;
	std::optional<Sync::File> file; // On the server of TGHub Sync.
	TimeId gone = 0; // As in Version, without the versions.

	// Since version 6. The chat of the message "replyTo", if it isn't this
	// one. Older versions didn't tell.
	PeerId replyPeer = 0;

	QStringList goneBy; // As in Version.

	[[nodiscard]] TimeId givenDate() const {
		return serverDate ? serverDate : date;
	}

	friend inline bool operator==(const Record&, const Record&) = default;
};

// What was removed only on this device: another one must not bring it back.
struct Hidden {
	MsgId id = 0;
	TimeId date = 0; // As Telegram gave it.
	// Of a version, zero for the whole message.
	TimeId version = 0;
	Sync::Id text = {};

	friend inline auto operator<=>(const Hidden&, const Hidden&) = default;
};

// Whether the message was deleted, not only marked as viewed.
[[nodiscard]] bool WasDeleted(const Record &record);

// Whether there is a copy to show in the chat, in lists and in search.
[[nodiscard]] bool IsShown(const Record &record);
[[nodiscard]] bool IsShown(const Version &version);
[[nodiscard]] bool HasShownVersions(const Record &record);

// How many wait for the decision of the person. What was erased meanwhile
// doesn't.
[[nodiscard]] bool WaitsGone(const Record &record);
[[nodiscard]] bool WaitsGone(const Record &record, const Version &version);
[[nodiscard]] int CountGone(const Record &record);

// What other devices have erased: it is deleted when the engine says so.
[[nodiscard]] int CountErased(const Record &record);

// This device isn't connected any more, so all of it is its own. What others
// had erased is dropped or shown again. False: the whole record is dropped.
[[nodiscard]] bool LeaveSync(Record &record, bool drop);

// Both are of one message: "was" is from the file that couldn't be read when
// "now" was saved.
void Unite(Record &now, Record &&was);

// The words for what we can't show as it was go before the text.
[[nodiscard]] TextWithEntities ShownText(
	const QString &described,
	TextWithEntities text);

void WriteRecord(QDataStream &stream, const Record &record);
[[nodiscard]] std::optional<Record> ReadRecord(
	QDataStream &stream,
	quint32 version);

void WriteHidden(QDataStream &stream, const base::flat_set<Hidden> &hidden);
// If not all of it could be read, the status of the stream tells.
[[nodiscard]] base::flat_set<Hidden> ReadHidden(QDataStream &stream);

} // namespace TGHub::MessageHistory
