/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "tghub/tghub_sync_cbor.h"

#include <compare>

// What goes into the engine of tghub-sync-core and what comes out. The order
// of the fields and the numbers are the format: core/src/record.rs and
// core/src/engine/types.rs there are the reference, with comments.
namespace TGHub::Sync {

using uint8 = std::uint8_t;
using uint32 = std::uint32_t;
using uint64 = std::uint64_t;

using Id = Fixed<16>;
using Hash = Fixed<32>;

// ---------------------------------------------------------------- records

enum class Scope : uint8 { Main = 0, Sensitive = 1 };
inline bool Known(Scope value) { return value <= Scope::Sensitive; }

enum class PeerKind : uint8 { User = 0, Group = 1, Channel = 2 };
inline bool Known(PeerKind value) { return value <= PeerKind::Channel; }

struct Peer {
	PeerKind kind = PeerKind::User;
	uint64 id = 0;

	static auto Fields(auto &self) { return std::tie(self.kind, self.id); }
	friend auto operator<=>(const Peer&, const Peer&) = default;
};

struct MsgId {
	uint32 date = 0;
	uint32 id = 0;

	static auto Fields(auto &self) { return std::tie(self.date, self.id); }
	friend auto operator<=>(const MsgId&, const MsgId&) = default;
};

struct MsgKey {
	Peer peer;
	uint32 date = 0;
	uint32 id = 0;

	[[nodiscard]] MsgId within() const { return { date, id }; }

	static auto Fields(auto &self) {
		return std::tie(self.peer, self.date, self.id);
	}
	friend auto operator<=>(const MsgKey&, const MsgKey&) = default;
};

struct VersionKey {
	MsgKey message;
	uint32 date = 0;
	Id text = {};

	static auto Fields(auto &self) {
		return std::tie(self.message, self.date, self.text);
	}
	friend auto operator<=>(const VersionKey&, const VersionKey&) = default;
};

enum class EntityKind : uint8 {
	Mention = 1,
	Hashtag = 2,
	BotCommand = 3,
	Url = 4,
	Email = 5,
	Bold = 6,
	Italic = 7,
	Code = 8,
	Pre = 9,
	TextUrl = 10,
	MentionName = 11,
	Phone = 12,
	Strike = 13,
	Blockquote = 14,
	Underline = 15,
	BankCard = 16,
	Spoiler = 17,
	CustomEmoji = 18,
	FormattedDate = 19,
	TonAddress = 20,
	Cashtag = 21,
};
inline bool Known(EntityKind value) {
	return (value >= EntityKind::Mention) && (value <= EntityKind::Cashtag);
}

struct Entity {
	uint32 offset = 0;
	uint32 length = 0;
	EntityKind kind = EntityKind::Bold;
	std::optional<uint64> id;
	std::optional<QString> text;

	static auto Fields(auto &self) {
		return std::tie(
			self.offset,
			self.length,
			self.kind,
			self.id,
			self.text);
	}
	friend bool operator==(const Entity&, const Entity&) = default;
};

struct Text {
	QString text;
	std::vector<Entity> entities;

	static auto Fields(auto &self) {
		return std::tie(self.text, self.entities);
	}
	friend bool operator==(const Text&, const Text&) = default;
};

struct Reply {
	std::optional<Peer> peer;
	std::optional<uint32> id;
	std::optional<Text> quote;

	static auto Fields(auto &self) {
		return std::tie(self.peer, self.id, self.quote);
	}
	friend bool operator==(const Reply&, const Reply&) = default;
};

struct Forward {
	std::optional<Peer> from;
	std::optional<QString> name;
	uint32 date = 0;
	std::optional<uint32> id;
	std::optional<QString> author;

	static auto Fields(auto &self) {
		return std::tie(
			self.from,
			self.name,
			self.date,
			self.id,
			self.author);
	}
	friend bool operator==(const Forward&, const Forward&) = default;
};

using ReactionEmoji = Case<0, QString>;
using ReactionCustom = Case<1, uint64>;
using ReactionStar = Case<2, bool>;
using ReactionKind = std::variant<
	ReactionEmoji,
	ReactionCustom,
	ReactionStar>;

struct Reaction {
	ReactionKind kind;
	uint32 count = 0;

	static auto Fields(auto &self) { return std::tie(self.kind, self.count); }
	friend bool operator==(const Reaction&, const Reaction&) = default;
};

enum class MediaKind : uint8 {
	Photo = 0,
	Video = 1,
	Round = 2,
	File = 3,
	Voice = 4,
	Music = 5,
	Gif = 6,
	Sticker = 7,
};
inline bool Known(MediaKind value) { return value <= MediaKind::Sticker; }

struct Media {
	MediaKind kind = MediaKind::Photo;
	uint64 size = 0;
	std::optional<QString> name;
	std::optional<QString> mime;
	std::optional<uint32> width;
	std::optional<uint32> height;
	std::optional<uint64> durationMs;
	std::optional<QString> title;
	std::optional<QString> performer;
	bool spoiler = false;
	std::optional<QByteArray> preview;
	std::optional<QByteArray> waveform;

	static auto Fields(auto &self) {
		return std::tie(
			self.kind,
			self.size,
			self.name,
			self.mime,
			self.width,
			self.height,
			self.durationMs,
			self.title,
			self.performer,
			self.spoiler,
			self.preview,
			self.waveform);
	}
	friend bool operator==(const Media&, const Media&) = default;
};

struct Content {
	std::optional<Peer> from;
	std::optional<uint32> edited;
	std::optional<uint32> topic;
	std::optional<uint64> group;
	std::optional<QString> author;
	std::optional<uint64> viaBot;
	Text text;
	std::optional<QString> described;
	std::optional<Media> media;
	std::optional<Reply> reply;
	std::optional<Forward> forward;
	std::optional<uint32> views;
	std::vector<Reaction> reactions;

	static auto Fields(auto &self) {
		return std::tie(
			self.from,
			self.edited,
			self.topic,
			self.group,
			self.author,
			self.viaBot,
			self.text,
			self.described,
			self.media,
			self.reply,
			self.forward,
			self.views,
			self.reactions);
	}
	friend bool operator==(const Content&, const Content&) = default;
};

// Facts about a copy.
inline constexpr auto kFactDeleted = uint32(1);
inline constexpr auto kFactBurned = uint32(2);
inline constexpr auto kFactViewed = uint32(4);
inline constexpr auto kFactKeptByMe = uint32(8);
inline constexpr auto kFactNoForwards = uint32(16);
inline constexpr auto kFactSelfDestruct = uint32(32);
inline constexpr auto kFactOutgoing = uint32(64);
inline constexpr auto kFactPost = uint32(128);

struct Copy {
	MsgKey key;
	uint32 captured = 0;
	uint32 flags = 0;
	Content content;

	static auto Fields(auto &self) {
		return std::tie(self.key, self.captured, self.flags, self.content);
	}
	friend bool operator==(const Copy&, const Copy&) = default;
};

struct Version {
	MsgKey message;
	uint32 date = 0;
	uint32 captured = 0;
	Text text;
	std::optional<Media> media;

	static auto Fields(auto &self) {
		return std::tie(
			self.message,
			self.date,
			self.captured,
			self.text,
			self.media);
	}
	friend bool operator==(const Version&, const Version&) = default;
};

struct EraseMessages {
	Peer peer;
	std::vector<MsgId> ids;
	std::optional<uint32> until;

	static auto Fields(auto &self) {
		return std::tie(self.peer, self.ids, self.until);
	}
	friend bool operator==(
		const EraseMessages&,
		const EraseMessages&) = default;
};

struct EraseVersions {
	Peer peer;
	std::vector<VersionKey> keys;
	std::optional<uint32> until;

	static auto Fields(auto &self) {
		return std::tie(self.peer, self.keys, self.until);
	}
	friend bool operator==(
		const EraseVersions&,
		const EraseVersions&) = default;
};

struct EraseMedia {
	Peer peer;
	std::vector<MsgId> ids;
	std::vector<MediaKind> kinds;
	std::optional<uint32> until;

	static auto Fields(auto &self) {
		return std::tie(self.peer, self.ids, self.kinds, self.until);
	}
	friend bool operator==(const EraseMedia&, const EraseMedia&) = default;
};

struct OwnClear {
	Peer peer;
	MsgId last;
	uint32 at = 0;

	static auto Fields(auto &self) {
		return std::tie(self.peer, self.last, self.at);
	}
	friend bool operator==(const OwnClear&, const OwnClear&) = default;
};

struct SeenIn {
	Peer peer;
	std::optional<uint32> root;

	static auto Fields(auto &self) { return std::tie(self.peer, self.root); }
	friend bool operator==(const SeenIn&, const SeenIn&) = default;
};

struct Seen {
	Peer peer;
	std::optional<uint32> root;
	MsgId last;

	static auto Fields(auto &self) {
		return std::tie(self.peer, self.root, self.last);
	}
	friend bool operator==(const Seen&, const Seen&) = default;
};

// Settings of saving messages, the first 19 numbered as SavingOption.
enum class SavingKey : uint8 {
	Deleted = 0,
	Translucent = 18,
	DeletedMark = 19,
	EditedMark = 20,
	KeepPrivate = 21,
	KeepGroups = 22,
	KeepChannels = 23,
};
inline bool Known(SavingKey value) {
	return value <= SavingKey::KeepChannels;
}

enum class GhostKey : uint8 {
	Read = 0,
	Stories = 1,
	Online = 2,
	Typing = 3,
	Offline = 4,
	ReadAfterAction = 5,
	Scheduled = 6,
	Silent = 7,
	SuggestStories = 8,
	LockRead = 9,
	LockStories = 10,
	LockOnline = 11,
	LockTyping = 12,
	LockOffline = 13,
};
inline bool Known(GhostKey value) { return value <= GhostKey::LockOffline; }

enum class ExceptionItem : uint8 { Save = 0, Read = 1, Typing = 2 };
inline bool Known(ExceptionItem value) {
	return value <= ExceptionItem::Typing;
}

struct ChatException {
	Peer peer;
	ExceptionItem item = ExceptionItem::Save;

	static auto Fields(auto &self) { return std::tie(self.peer, self.item); }
	friend bool operator==(
		const ChatException&,
		const ChatException&) = default;
};

enum class ServerKey : uint8 { KeepCopies = 0, KeepMedia = 1 };
inline bool Known(ServerKey value) { return value <= ServerKey::KeepMedia; }

using KeySaving = Case<0, SavingKey>;
using KeyGhost = Case<1, GhostKey>;
using KeyException = Case<2, ChatException>;
using KeyServer = Case<3, ServerKey>;
using SettingKey = std::variant<
	KeySaving,
	KeyGhost,
	KeyException,
	KeyServer>;

using ValueNumber = Case<0, uint32>;
using ValueText = Case<1, QString>;
using SettingValue = std::variant<ValueNumber, ValueText>;

struct Stamp {
	uint64 ms = 0;
	uint32 counter = 0;

	static auto Fields(auto &self) { return std::tie(self.ms, self.counter); }
	friend bool operator==(const Stamp&, const Stamp&) = default;
};

struct SeenChange {
	Id device = {};
	Stamp stamp;

	static auto Fields(auto &self) {
		return std::tie(self.device, self.stamp);
	}
	friend bool operator==(const SeenChange&, const SeenChange&) = default;
};

struct SettingChange {
	SettingKey key;
	SettingValue value;
	Stamp stamp;
	std::vector<SeenChange> seen;

	static auto Fields(auto &self) {
		return std::tie(self.key, self.value, self.stamp, self.seen);
	}
	friend bool operator==(
		const SettingChange&,
		const SettingChange&) = default;
};

using TargetCopy = Case<0, MsgKey>;
using TargetVersion = Case<1, VersionKey>;
using Target = std::variant<TargetCopy, TargetVersion>;

[[nodiscard]] inline const MsgKey &MessageOf(const Target &target) {
	const auto copy = std::get_if<TargetCopy>(&target);
	return copy ? copy->value : std::get<TargetVersion>(target).value.message;
}

struct File {
	Target target;
	Id blob = {};
	uint64 size = 0;
	Hash content = {};

	static auto Fields(auto &self) {
		return std::tie(self.target, self.blob, self.size, self.content);
	}
	friend bool operator==(const File&, const File&) = default;
};

struct Evict {
	std::vector<Id> blobs;

	static auto Fields(auto &self) { return std::tie(self.blobs); }
	friend bool operator==(const Evict&, const Evict&) = default;
};

struct Broken {
	std::vector<Id> blobs;

	static auto Fields(auto &self) { return std::tie(self.blobs); }
	friend bool operator==(const Broken&, const Broken&) = default;
};

struct Reached {
	Id device = {};
	uint64 seq = 0;
	Hash hash = {};

	static auto Fields(auto &self) {
		return std::tie(self.device, self.seq, self.hash);
	}
	friend bool operator==(const Reached&, const Reached&) = default;
};

struct Held {
	std::optional<MediaKind> kind;
	uint32 count = 0;
	uint64 bytes = 0;

	static auto Fields(auto &self) {
		return std::tie(self.kind, self.count, self.bytes);
	}
	friend bool operator==(const Held&, const Held&) = default;
};

struct Report {
	uint32 at = 0;
	uint32 understands = 0;
	std::vector<Reached> reached;
	std::vector<Held> held;

	static auto Fields(auto &self) {
		return std::tie(
			self.at,
			self.understands,
			self.reached,
			self.held);
	}
	friend bool operator==(const Report&, const Report&) = default;
};

struct Announcement {
	Id blob = {};
	Hash digest = {};

	static auto Fields(auto &self) {
		return std::tie(self.blob, self.digest);
	}
	friend bool operator==(
		const Announcement&,
		const Announcement&) = default;
};

using BodyCopy = Case<0, Copy>;
using BodyVersion = Case<1, Version>;
using BodyEraseMessages = Case<2, EraseMessages>;
using BodyEraseVersions = Case<3, EraseVersions>;
using BodyEraseMedia = Case<4, EraseMedia>;
using BodyOwnClear = Case<5, OwnClear>;
using BodySeen = Case<6, Seen>;
using BodyChange = Case<7, SettingChange>;
using BodySnapshot = Case<8, Announcement>;
using BodyFile = Case<9, File>;
using BodyEvict = Case<10, Evict>;
using BodyReport = Case<11, Report>;
using BodyBroken = Case<12, Broken>;
using Body = std::variant<
	BodyCopy,
	BodyVersion,
	BodyEraseMessages,
	BodyEraseVersions,
	BodyEraseMedia,
	BodyOwnClear,
	BodySeen,
	BodyChange,
	BodySnapshot,
	BodyFile,
	BodyEvict,
	BodyReport,
	BodyBroken>;

// ---------------------------------------------------------------- commands

// The Telegram session of a device, as account.getAuthorizations tells it.
struct Session {
	uint64 hash = 0;
	uint64 dateCreated = 0;
	uint64 apiId = 0;
	QString platform;
	QString deviceModel;

	static auto Fields(auto &self) {
		return std::tie(
			self.hash,
			self.dateCreated,
			self.apiId,
			self.platform,
			self.deviceModel);
	}
	friend bool operator==(const Session&, const Session&) = default;
};

struct Answered {
	uint64 task = 0;
	std::optional<QByteArray> result;

	static auto Fields(auto &self) {
		return std::tie(self.task, self.result);
	}
	friend bool operator==(const Answered&, const Answered&) = default;
};

struct Create {
	std::optional<Id> invite;
	std::optional<Hash> member;
	Session session;

	static auto Fields(auto &self) {
		return std::tie(self.invite, self.member, self.session);
	}
	friend bool operator==(const Create&, const Create&) = default;
};

struct Join {
	QString code;
	Session session;

	static auto Fields(auto &self) {
		return std::tie(self.code, self.session);
	}
	friend bool operator==(const Join&, const Join&) = default;
};

struct Merged {
	Scope scope = Scope::Main;
	Body body;

	static auto Fields(auto &self) { return std::tie(self.scope, self.body); }
	friend bool operator==(const Merged&, const Merged&) = default;
};

struct Setting {
	SettingKey key;
	SettingValue value;

	static auto Fields(auto &self) { return std::tie(self.key, self.value); }
	friend bool operator==(const Setting&, const Setting&) = default;
};

struct Revoke {
	Id device = {};
	bool ended = false;
	std::optional<uint64> since;

	static auto Fields(auto &self) {
		return std::tie(self.device, self.ended, self.since);
	}
	friend bool operator==(const Revoke&, const Revoke&) = default;
};

struct Upload {
	Scope scope = Scope::Main;
	Target target;
	uint64 size = 0;
	Hash content = {};
	bool again = false;

	static auto Fields(auto &self) {
		return std::tie(
			self.scope,
			self.target,
			self.size,
			self.content,
			self.again);
	}
	friend bool operator==(const Upload&, const Upload&) = default;
};

struct Download {
	Scope scope = Scope::Main;
	File file;

	static auto Fields(auto &self) { return std::tie(self.scope, self.file); }
	friend bool operator==(const Download&, const Download&) = default;
};

using CommandTick = Case<0, Unit>;
using CommandAnswer = Case<1, Answered>;
using CommandListen = Case<2, bool>;
using CommandResume = Case<3, Unit>;
using CommandCreate = Case<10, Create>;
using CommandJoin = Case<11, Join>;
using CommandRecord = Case<20, Merged>;
using CommandSet = Case<21, Setting>;
using CommandHeld = Case<22, std::vector<Held>>;
using CommandShow = Case<23, std::optional<QByteArray>>;
using CommandInvite = Case<30, bool>;
using CommandApprove = Case<31, bool>;
using CommandStopPairing = Case<32, Unit>;
using CommandRevoke = Case<33, Revoke>;
using CommandLeave = Case<34, Unit>;
using CommandUpload = Case<40, Upload>;
using CommandDownload = Case<41, Download>;
using CommandCancel = Case<42, Target>;
using CommandUploads = Case<43, bool>;
using CommandCleanup = Case<44, Unit>;
using CommandRewrap = Case<45, Unit>;
using CommandUsage = Case<46, Unit>;
using Command = std::variant<
	CommandTick,
	CommandAnswer,
	CommandListen,
	CommandResume,
	CommandCreate,
	CommandJoin,
	CommandRecord,
	CommandSet,
	CommandHeld,
	CommandShow,
	CommandInvite,
	CommandApprove,
	CommandStopPairing,
	CommandRevoke,
	CommandLeave,
	CommandUpload,
	CommandDownload,
	CommandCancel,
	CommandUploads,
	CommandCleanup,
	CommandRewrap,
	CommandUsage>;

// ---------------------------------------------------------------- output

enum class RowClass : uint8 { Plain = 0, Secret = 1, Lazy = 2 };
inline bool Known(RowClass value) { return value <= RowClass::Lazy; }

struct RowChange {
	QByteArray key;
	std::optional<QByteArray> value;
	RowClass type = RowClass::Plain;

	static auto Fields(auto &self) {
		return std::tie(self.key, self.value, self.type);
	}
	friend bool operator==(const RowChange&, const RowChange&) = default;
};

struct Send {
	QByteArray body;
	uint32 timeout = 0;

	static auto Fields(auto &self) {
		return std::tie(self.body, self.timeout);
	}
	friend bool operator==(const Send&, const Send&) = default;
};

struct ReadPart {
	std::optional<Target> upload;
	Id blob = {};
	uint64 offset = 0;
	uint32 length = 0;

	static auto Fields(auto &self) {
		return std::tie(
			self.upload,
			self.blob,
			self.offset,
			self.length);
	}
	friend bool operator==(const ReadPart&, const ReadPart&) = default;
};

using ActionSend = Case<0, Send>;
using ActionLoad = Case<1, std::vector<QByteArray>>;
using ActionRead = Case<2, ReadPart>;
using Action = std::variant<ActionSend, ActionLoad, ActionRead>;

struct Task {
	uint64 id = 0;
	std::optional<uint64> replaces;
	Action action;

	static auto Fields(auto &self) {
		return std::tie(self.id, self.replaces, self.action);
	}
	friend bool operator==(const Task&, const Task&) = default;
};

struct Reported {
	Id device = {};
	Report report;

	static auto Fields(auto &self) {
		return std::tie(self.device, self.report);
	}
	friend bool operator==(const Reported&, const Reported&) = default;
};

using LostMessage = Case<0, Target>;
using LostFile = Case<1, Target>;
using LostSeen = Case<2, SeenIn>;
using LostSetting = Case<3, SettingKey>;
using Lost = std::variant<LostMessage, LostFile, LostSeen, LostSetting>;

struct Gone {
	Scope scope = Scope::Main;
	Lost what;
	std::vector<Id> by;

	static auto Fields(auto &self) {
		return std::tie(self.scope, self.what, self.by);
	}
	friend bool operator==(const Gone&, const Gone&) = default;
};

struct Head {
	uint64 seq = 0;
	Hash hash = {};

	static auto Fields(auto &self) { return std::tie(self.seq, self.hash); }
	friend bool operator==(const Head&, const Head&) = default;
};

struct Device {
	Id id = {};
	Session session;
	uint64 joined = 0;
	bool connected = false;
	bool current = false;
	bool pending = false;

	static auto Fields(auto &self) {
		return std::tie(
			self.id,
			self.session,
			self.joined,
			self.connected,
			self.current,
			self.pending);
	}
	friend bool operator==(const Device&, const Device&) = default;
};

struct Devices {
	Head head;
	std::vector<Device> devices;

	static auto Fields(auto &self) {
		return std::tie(self.head, self.devices);
	}
	friend bool operator==(const Devices&, const Devices&) = default;
};

struct Removed {
	Id device = {};
	std::vector<Id> by;
	bool ended = false;

	static auto Fields(auto &self) {
		return std::tie(self.device, self.by, self.ended);
	}
	friend bool operator==(const Removed&, const Removed&) = default;
};

struct Distrusted {
	Id device = {};
	std::vector<Id> by;

	static auto Fields(auto &self) { return std::tie(self.device, self.by); }
	friend bool operator==(const Distrusted&, const Distrusted&) = default;
};

enum class RecoveryChange : uint8 {
	Set = 0,
	Replaced = 1,
	Dropped = 2,
	Void = 3,
};
inline bool Known(RecoveryChange value) {
	return value <= RecoveryChange::Void;
}

struct Recovery {
	RecoveryChange change = RecoveryChange::Set;
	std::vector<Id> by;

	static auto Fields(auto &self) { return std::tie(self.change, self.by); }
	friend bool operator==(const Recovery&, const Recovery&) = default;
};

struct ShownCode {
	QString code;
	uint64 until = 0;

	static auto Fields(auto &self) { return std::tie(self.code, self.until); }
	friend bool operator==(const ShownCode&, const ShownCode&) = default;
};

enum class PairingFailure : uint8 {
	Code = 0,
	Timeout = 1,
	Refused = 2,
	Suspicious = 3,
	Full = 4,
};
inline bool Known(PairingFailure value) {
	return value <= PairingFailure::Full;
}

struct Part {
	Id blob = {};
	uint64 offset = 0;
	QByteArray data;

	static auto Fields(auto &self) {
		return std::tie(self.blob, self.offset, self.data);
	}
	friend bool operator==(const Part&, const Part&) = default;
};

enum class FileFailure : uint8 { Gone = 0, Wrong = 1, Unreadable = 2 };
inline bool Known(FileFailure value) {
	return value <= FileFailure::Unreadable;
}

struct FileFailed {
	Target target;
	FileFailure reason = FileFailure::Gone;

	static auto Fields(auto &self) {
		return std::tie(self.target, self.reason);
	}
	friend bool operator==(const FileFailed&, const FileFailed&) = default;
};

struct Usage {
	uint64 blobs = 0;
	uint64 text = 0;
	uint64 user = 0;
	std::optional<uint64> userLimit;

	static auto Fields(auto &self) {
		return std::tie(self.blobs, self.text, self.user, self.userLimit);
	}
	friend bool operator==(const Usage&, const Usage&) = default;
};

enum class Limit : uint8 {
	Space = 0,
	User = 1,
	Server = 2,
	Chain = 3,
	Spaces = 4,
};
inline bool Known(Limit value) { return value <= Limit::Spaces; }

enum class Denied : uint8 {
	Unknown = 0,
	Removed = 1,
	Blocked = 2,
	UserDisabled = 3,
	NotConfirmed = 4,
};
inline bool Known(Denied value) { return value <= Denied::NotConfirmed; }

struct Contradiction {
	Id log = {};
	Id by = {};

	static auto Fields(auto &self) { return std::tie(self.log, self.by); }
	friend bool operator==(
		const Contradiction&,
		const Contradiction&) = default;
};

using WarningServer = Case<0, Unit>;
using WarningRestored = Case<1, std::optional<uint64>>;
using WarningMoved = Case<2, QString>;
using WarningNoRoom = Case<3, Limit>;
using WarningDenied = Case<4, Denied>;
using WarningInviteGone = Case<5, Unit>;
using WarningWithheld = Case<6, Id>;
using WarningSilent = Case<7, Id>;
using WarningNotUnderstood = Case<8, Id>;
using WarningNotRemoved = Case<9, Id>;
using WarningNoSnapshot = Case<10, Scope>;
using WarningClock = Case<11, Unit>;
using WarningUnreadable = Case<12, Id>;
using WarningStillCounts = Case<13, Id>;
using WarningContradicts = Case<14, Contradiction>;
using WarningLeftOut = Case<15, std::vector<Id>>;
using WarningUnsent = Case<16, uint32>;
using WarningNotConnected = Case<17, Unit>;
using WarningAlsoRemoved = Case<18, std::vector<Id>>;
using WarningNothingSince = Case<19, Id>;
using Warning = std::variant<
	WarningServer,
	WarningRestored,
	WarningMoved,
	WarningNoRoom,
	WarningDenied,
	WarningInviteGone,
	WarningWithheld,
	WarningSilent,
	WarningNotUnderstood,
	WarningNotRemoved,
	WarningNoSnapshot,
	WarningClock,
	WarningUnreadable,
	WarningStillCounts,
	WarningContradicts,
	WarningLeftOut,
	WarningUnsent,
	WarningNotConnected,
	WarningAlsoRemoved,
	WarningNothingSince>;

struct Fork {
	uint64 seq = 0;
	std::vector<Id> known;
	std::vector<Id> other;

	static auto Fields(auto &self) {
		return std::tie(self.seq, self.known, self.other);
	}
	friend bool operator==(const Fork&, const Fork&) = default;
};

using StopLeft = Case<0, Unit>;
using StopRemoved = Case<1, Unit>;
using StopFork = Case<2, Fork>;
using StopLogFork = Case<3, Id>;
using StopRollback = Case<4, Unit>;
using StopLogLost = Case<5, Unit>;
using StopDamaged = Case<7, Unit>;
using Stop = std::variant<
	StopLeft,
	StopRemoved,
	StopFork,
	StopLogFork,
	StopRollback,
	StopLogLost,
	StopDamaged>;

using EventMerged = Case<0, Merged>;
using EventSetting = Case<1, Setting>;
using EventHidden = Case<2, MsgKey>;
using EventReported = Case<3, Reported>;
using EventShown = Case<4, std::optional<QByteArray>>;
using EventGone = Case<5, Gone>;
using EventErased = Case<6, Merged>;
using EventReturned = Case<7, Merged>;
using EventSynced = Case<10, Unit>;
using EventDevices = Case<11, Devices>;
using EventRemoved = Case<12, Removed>;
using EventMember = Case<13, Hash>;
using EventDeletedAfter = Case<14, std::optional<uint32>>;
using EventDistrusted = Case<15, Distrusted>;
using EventRecovery = Case<16, Recovery>;
using EventCode = Case<20, ShownCode>;
using EventAsks = Case<21, Session>;
using EventPaired = Case<22, Unit>;
using EventPairingFailed = Case<23, PairingFailure>;
using EventUploaded = Case<30, File>;
using EventPart = Case<31, Part>;
using EventDownloaded = Case<32, File>;
using EventFileFailed = Case<33, FileFailed>;
using EventMissing = Case<34, Merged>;
using EventUsage = Case<35, Usage>;
using EventWarning = Case<40, Warning>;
using EventStopped = Case<41, Stop>;
using Event = std::variant<
	EventMerged,
	EventSetting,
	EventHidden,
	EventReported,
	EventShown,
	EventGone,
	EventErased,
	EventReturned,
	EventSynced,
	EventDevices,
	EventRemoved,
	EventMember,
	EventDeletedAfter,
	EventDistrusted,
	EventRecovery,
	EventCode,
	EventAsks,
	EventPaired,
	EventPairingFailed,
	EventUploaded,
	EventPart,
	EventDownloaded,
	EventFileFailed,
	EventMissing,
	EventUsage,
	EventWarning,
	EventStopped>;

struct Output {
	std::vector<Event> events;
	std::vector<RowChange> changes;
	std::vector<Task> tasks;
	std::optional<uint64> wake;
	uint32 queued = 0;

	static auto Fields(auto &self) {
		return std::tie(
			self.events,
			self.changes,
			self.tasks,
			self.wake,
			self.queued);
	}
	friend bool operator==(const Output&, const Output&) = default;
};

} // namespace TGHub::Sync
