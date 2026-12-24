/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once
#include "tghub/tghub_sync_translate.h"

#include <QtCore/QCryptographicHash>

namespace TGHub::Sync {
namespace {

using MessageHistory::RecordFlag;
using MessageHistory::UsageKind;
using MessageHistory::VersionFlag;

constexpr auto kServiceChat = UserId(777000);
constexpr auto kCodesChat = UserId(489000);
constexpr auto kBotFather = UserId(93372553);

// In all chats that aren't forums, and in the general topic.
constexpr auto kNoTopic = ::MsgId(1);

constexpr auto kIdsInRecord = 200;
constexpr auto kKeysInRecord = 60;

template <typename Type>
[[nodiscard]] std::optional<uint32> Positive(Type value) {
	return (value > 0 && uint64(value) <= 0xFFFFFFFFULL)
		? uint32(value)
		: std::optional<uint32>();
}

[[nodiscard]] TimeId DateTo(uint32 date) {
	return TimeId(std::min(date, uint32(0x7FFFFFFF)));
}

[[nodiscard]] std::optional<QString> NotEmpty(const QString &text) {
	return text.isEmpty() ? std::nullopt : std::make_optional(text);
}

// As the order of the fields in the engine, texts as UTF-8.
[[nodiscard]] auto Order(const Entity &entity) {
	return std::make_tuple(
		entity.offset,
		entity.length,
		entity.kind,
		entity.id,
		entity.text
			? std::make_optional(entity.text->toUtf8().toStdString())
			: std::nullopt);
}

[[nodiscard]] std::optional<Entity> EntityFrom(const EntityInText &entity) {
	auto result = Entity{
		.offset = uint32(entity.offset()),
		.length = uint32(entity.length()),
	};
	const auto plain = [&](EntityKind kind) {
		result.kind = kind;
		return result;
	};
	const auto &data = entity.data();
	switch (entity.type()) {
	case EntityType::Url: return plain(EntityKind::Url);
	case EntityType::Email: return plain(EntityKind::Email);
	case EntityType::Hashtag: return plain(EntityKind::Hashtag);
	case EntityType::Cashtag: return plain(EntityKind::Cashtag);
	case EntityType::Mention: return plain(EntityKind::Mention);
	case EntityType::BotCommand: return plain(EntityKind::BotCommand);
	case EntityType::Phone: return plain(EntityKind::Phone);
	case EntityType::BankCard: return plain(EntityKind::BankCard);
	case EntityType::TonAddress: return plain(EntityKind::TonAddress);
	case EntityType::Bold: return plain(EntityKind::Bold);
	case EntityType::Italic: return plain(EntityKind::Italic);
	case EntityType::Underline: return plain(EntityKind::Underline);
	case EntityType::StrikeOut: return plain(EntityKind::Strike);
	case EntityType::Code: return plain(EntityKind::Code);
	case EntityType::Spoiler: return plain(EntityKind::Spoiler);
	case EntityType::Pre:
		result.text = NotEmpty(data);
		return plain(EntityKind::Pre);
	case EntityType::CustomUrl:
		if (data.isEmpty() || data.startsWith(u"internal:"_q)) {
			return std::nullopt;
		}
		result.text = data;
		return plain(EntityKind::TextUrl);
	case EntityType::MentionName:
		result.id = TextUtilities::MentionNameDataToFields(data).userId;
		return *result.id
			? std::make_optional(plain(EntityKind::MentionName))
			: std::nullopt;
	case EntityType::Blockquote:
		if (!data.isEmpty()) {
			result.id = 1;
		}
		return plain(EntityKind::Blockquote);
	case EntityType::CustomEmoji: {
		auto ok = false;
		result.id = data.toULongLong(&ok);
		return ok
			? std::make_optional(plain(EntityKind::CustomEmoji))
			: std::nullopt;
	}
	case EntityType::FormattedDate: {
		const auto [date, flags] = DeserializeFormattedDateData(data);
		if (date <= 0) {
			return std::nullopt;
		}
		result.id = uint64(date);
		result.text = QString::number(flags.value());
		return plain(EntityKind::FormattedDate);
	}
	}
	return std::nullopt; // Only of this client.
}

[[nodiscard]] std::optional<EntityInText> EntityTo(
		const Entity &entity,
		UserId self) {
	const auto make = [&](EntityType type, const QString &data = QString()) {
		return EntityInText(
			type,
			int(entity.offset),
			int(entity.length),
			data);
	};
	const auto text = entity.text.value_or(QString());
	switch (entity.kind) {
	case EntityKind::Mention: return make(EntityType::Mention);
	case EntityKind::Hashtag: return make(EntityType::Hashtag);
	case EntityKind::BotCommand: return make(EntityType::BotCommand);
	case EntityKind::Url: return make(EntityType::Url);
	case EntityKind::Email: return make(EntityType::Email);
	case EntityKind::Bold: return make(EntityType::Bold);
	case EntityKind::Italic: return make(EntityType::Italic);
	case EntityKind::Code: return make(EntityType::Code);
	case EntityKind::Pre: return make(EntityType::Pre, text);
	case EntityKind::TextUrl:
		// These addresses do things in this client by themselves.
		if (text.isEmpty()
			|| text.startsWith(u"internal:"_q, Qt::CaseInsensitive)
			|| text.startsWith(u"tghub-sync:"_q, Qt::CaseInsensitive)) {
			return std::nullopt;
		}
		return make(EntityType::CustomUrl, text);
	case EntityKind::MentionName:
		if (!entity.id || !*entity.id) {
			return std::nullopt;
		}
		return make(
			EntityType::MentionName,
			TextUtilities::MentionNameDataFromFields({
				.selfId = self.bare,
				.userId = *entity.id,
			}));
	case EntityKind::Phone: return make(EntityType::Phone);
	case EntityKind::Strike: return make(EntityType::StrikeOut);
	case EntityKind::Blockquote:
		return make(
			EntityType::Blockquote,
			(entity.id == 1) ? u"1"_q : QString());
	case EntityKind::Underline: return make(EntityType::Underline);
	case EntityKind::BankCard: return make(EntityType::BankCard);
	case EntityKind::Spoiler: return make(EntityType::Spoiler);
	case EntityKind::CustomEmoji:
		if (!entity.id) {
			return std::nullopt;
		}
		return make(EntityType::CustomEmoji, QString::number(*entity.id));
	case EntityKind::FormattedDate: {
		auto ok = false;
		const auto flags = text.toUInt(&ok);
		if (!ok || flags > 0x3F || !entity.id
			|| !*entity.id || *entity.id > 0x7FFFFFFF) {
			return std::nullopt;
		}
		return make(
			EntityType::FormattedDate,
			SerializeFormattedDateData(
				int32(*entity.id),
				FormattedDateFlags::from_raw(uint8(flags))));
	}
	case EntityKind::TonAddress: return make(EntityType::TonAddress);
	case EntityKind::Cashtag: return make(EntityType::Cashtag);
	}
	return std::nullopt;
}

[[nodiscard]] uint32 FactsFrom(const MessageHistory::Record &record) {
	const auto flags = record.flags;
	const auto fact = [&](quint32 flag, uint32 value) {
		return (flags & flag) ? value : 0;
	};
	return (MessageHistory::WasDeleted(record) ? kFactDeleted : 0)
		| fact(RecordFlag::Burned, kFactBurned | kFactSelfDestruct)
		| (((flags & RecordFlag::Burned)
			&& !(flags & (RecordFlag::BurnedUnsent
				| RecordFlag::BurnedOpened))) ? kFactViewed : 0)
		| fact(RecordFlag::KeptByMe, kFactKeptByMe)
		| fact(
			(quint32(RecordFlag::NoForwards) | RecordFlag::ForwardsUnknown),
			kFactNoForwards)
		| fact(RecordFlag::SelfDestruct, kFactSelfDestruct)
		| fact(RecordFlag::Out, kFactOutgoing)
		| fact(RecordFlag::Post, kFactPost);
}

[[nodiscard]] quint32 FactsTo(uint32 facts) {
	const auto flag = [&](uint32 fact, quint32 value) {
		return (facts & fact) ? value : quint32();
	};
	const auto burned = (facts & kFactBurned) != 0;
	const auto deleted = (facts & kFactDeleted) != 0;
	const auto viewed = (facts & kFactViewed) != 0;
	return flag(kFactBurned, RecordFlag::Burned)
		| ((burned && deleted && !viewed) ? RecordFlag::BurnedUnsent : 0)
		| ((burned && deleted && viewed) ? RecordFlag::BurnedRemoved : 0)
		| ((burned && !deleted && !viewed) ? RecordFlag::BurnedOpened : 0)
		| flag(kFactKeptByMe, RecordFlag::KeptByMe)
		| flag(kFactNoForwards, RecordFlag::NoForwards)
		| flag(kFactSelfDestruct, RecordFlag::SelfDestruct)
		| flag(kFactOutgoing, RecordFlag::Out)
		| flag(kFactPost, RecordFlag::Post);
}

// In a topic a reply to its first message only says which topic it is.
[[nodiscard]] std::optional<Reply> ReplyFrom(
		PeerId chat,
		const MessageHistory::Record &record) {
	const auto id = Positive(record.replyTo.bare);
	const auto other = record.replyPeer && (record.replyPeer != chat);
	const auto inTopic = (record.topicRootId != kNoTopic);
	if (!id || (!other && inTopic && record.replyTo == record.topicRootId)) {
		return std::nullopt;
	} else if (!other) {
		return Reply{ .id = id };
	}
	// The number alone would be taken for a message of this chat.
	const auto peer = PeerFrom(record.replyPeer);
	return peer
		? std::make_optional(Reply{ .peer = peer, .id = id })
		: std::nullopt;
}

[[nodiscard]] Forward ForwardFrom(const MessageHistory::Forward &forward) {
	const auto from = PeerFrom(forward.sender);
	return {
		.from = from,
		.name = from ? std::nullopt : NotEmpty(forward.senderName),
		.date = Positive(forward.date).value_or(0),
		.id = Positive(forward.originalId.bare),
		.author = NotEmpty(forward.postAuthor),
	};
}

[[nodiscard]] MessageHistory::Forward ForwardTo(const Forward &forward) {
	return {
		.sender = forward.from ? PeerTo(*forward.from) : PeerId(),
		.senderName = forward.name.value_or(QString()),
		.date = DateTo(forward.date),
		.originalId = forward.id.value_or(0),
		.postAuthor = forward.author.value_or(QString()),
	};
}

[[nodiscard]] std::vector<Reaction> ReactionsFrom(
		const std::vector<MessageHistory::SavedReaction> &reactions) {
	auto result = std::vector<Reaction>();
	for (const auto &reaction : reactions) {
		if (const auto count = Positive(reaction.count)) {
			result.push_back({
				.kind = (reaction.custom
					? ReactionKind(ReactionCustom{ reaction.custom })
					: ReactionKind(ReactionEmoji{ reaction.emoji })),
				.count = *count,
			});
		}
	}
	return result;
}

// Paid ones aren't kept here.
[[nodiscard]] std::vector<MessageHistory::SavedReaction> ReactionsTo(
		const std::vector<Reaction> &reactions) {
	auto result = std::vector<MessageHistory::SavedReaction>();
	for (const auto &reaction : reactions) {
		const auto count = DateTo(reaction.count);
		if (const auto emoji = std::get_if<ReactionEmoji>(&reaction.kind)) {
			result.push_back({ .emoji = emoji->value, .count = count });
		} else if (const auto custom = std::get_if<ReactionCustom>(
				&reaction.kind)) {
			result.push_back({ .custom = custom->value, .count = count });
		}
	}
	return result;
}

template <typename Type>
void SortUnique(std::vector<Type> &list) {
	ranges::sort(list);
	list.erase(ranges::unique(list), end(list));
}

template <typename Type, typename Callback>
void InParts(const std::vector<Type> &list, int limit, Callback &&callback) {
	auto from = begin(list);
	do {
		const auto left = int(end(list) - from);
		const auto till = from + std::min(left, limit);
		callback(std::vector<Type>(from, till));
		from = till;
	} while (from != end(list));
}

} // namespace

std::optional<Peer> PeerFrom(PeerId id) {
	const auto make = [](PeerKind kind, uint64 bare) {
		return bare ? std::make_optional(Peer{ kind, bare }) : std::nullopt;
	};
	return peerIsUser(id)
		? make(PeerKind::User, peerToUser(id).bare)
		: peerIsChat(id)
		? make(PeerKind::Group, peerToChat(id).bare)
		: peerIsChannel(id)
		? make(PeerKind::Channel, peerToChannel(id).bare)
		: std::nullopt;
}

PeerId PeerTo(const Peer &peer) {
	if (!peer.id || peer.id > PeerId::kChatTypeMask) {
		return PeerId();
	}
	switch (peer.kind) {
	case PeerKind::User: return peerFromUser(UserId(peer.id));
	case PeerKind::Group: return peerFromChat(ChatId(peer.id));
	case PeerKind::Channel: return peerFromChannel(ChannelId(peer.id));
	}
	return PeerId();
}

bool Travels(PeerId chat, UserId self) {
	return PeerFrom(chat).has_value()
		&& (chat != peerFromUser(self))
		&& (chat != peerFromUser(kServiceChat))
		&& (chat != peerFromUser(kCodesChat))
		&& (chat != peerFromUser(kBotFather));
}

Text TextFrom(const TextWithEntities &text) {
	auto result = Text{ .text = text.text };
	for (const auto &entity : text.entities) {
		if (entity.validForText(text.text.size())) {
			if (auto translated = EntityFrom(entity)) {
				result.entities.push_back(std::move(*translated));
			}
		}
	}
	ranges::sort(result.entities, ranges::less(), Order);
	result.entities.erase(
		ranges::unique(result.entities),
		end(result.entities));
	return result;
}

TextWithEntities TextTo(const Text &text, UserId self) {
	auto result = TextWithEntities{ text.text };
	const auto size = uint64(text.text.size());
	for (const auto &entity : text.entities) {
		if (!entity.length || uint64(entity.offset) + entity.length > size) {
			continue;
		} else if (auto translated = EntityTo(entity, self)) {
			result.entities.push_back(std::move(*translated));
		}
	}
	return result;
}

std::optional<MsgKey> KeyFrom(
		PeerId chat,
		const MessageHistory::Record &record) {
	const auto peer = PeerFrom(chat);
	const auto date = Positive(record.givenDate());
	const auto id = Positive(record.id.bare);
	return (peer && date && id)
		? std::make_optional(MsgKey{ *peer, *date, *id })
		: std::nullopt;
}

VersionKey KeyFrom(const Version &version) {
	auto result = VersionKey{
		.message = version.message,
		.date = version.date,
	};
	const auto hash = QCryptographicHash::hash(
		version.text.text.toUtf8(),
		QCryptographicHash::Sha256);
	memcpy(result.text.data(), hash.constData(), result.text.size());
	return result;
}

std::optional<VersionKey> KeyFrom(
		PeerId chat,
		const MessageHistory::Record &record,
		const MessageHistory::Version &version) {
	const auto translated = VersionFrom(chat, record, version);
	return translated
		? std::make_optional(KeyFrom(*translated))
		: std::nullopt;
}

std::optional<Copy> CopyFrom(
		PeerId chat,
		const MessageHistory::Record &record) {
	const auto key = KeyFrom(chat, record);
	const auto captured = Positive(record.deleted);
	if (!key || !captured) {
		return std::nullopt;
	}
	const auto topic = (record.topicRootId != kNoTopic)
		? Positive(record.topicRootId.bare)
		: std::nullopt;
	return Copy{
		.key = *key,
		.captured = *captured,
		.flags = FactsFrom(record),
		.content = {
			.from = PeerFrom(record.from),
			.edited = Positive(record.editDate),
			.topic = topic,
			.group = (record.groupedId
				? std::make_optional(record.groupedId)
				: std::nullopt),
			.author = NotEmpty(record.postAuthor),
			.text = TextFrom(record.text),
			.described = NotEmpty(record.described),
			.media = ((record.flags & RecordFlag::OfPreview)
				? std::nullopt
				: record.about),
			.reply = ReplyFrom(chat, record),
			.forward = (record.forward
				? std::make_optional(ForwardFrom(*record.forward))
				: std::nullopt),
			.views = Positive(record.views),
			.reactions = ReactionsFrom(record.reactions),
		},
	};
}

std::optional<Version> VersionFrom(
		PeerId chat,
		const MessageHistory::Record &record,
		const MessageHistory::Version &version) {
	const auto key = KeyFrom(chat, record);
	const auto date = Positive(version.date);
	const auto captured = Positive(version.replaced);
	if (!key || !date || !captured) {
		return std::nullopt;
	}
	return Version{
		.message = *key,
		.date = *date,
		.captured = *captured,
		.text = TextFrom(MessageHistory::ShownText(
			version.described,
			version.text)),
		.media = ((version.flags & VersionFlag::VersionOfPreview)
			? std::nullopt
			: version.about),
	};
}

bool IsCopy(uint32 facts) {
	return (facts & (kFactDeleted | kFactViewed | kFactBurned)) != 0;
}

void Apply(
		MessageHistory::Record &record,
		const Copy &copy,
		UserId self) {
	const auto &content = copy.content;
	constexpr auto kOwn = quint32(RecordFlag::Foreign)
		| RecordFlag::MediaRemoved
		| RecordFlag::RowHidden
		| RecordFlag::Erased
		| RecordFlag::MediaErased
		| RecordFlag::MediaHidden
		| RecordFlag::Repeat
		| RecordFlag::FileGone
		| RecordFlag::FileRepeat
		// No record takes these off, see docs/spec/sync-clients.md.
		| RecordFlag::NoForwards
		| RecordFlag::SelfDestruct;
	const auto preview = record.media.isEmpty()
		? quint32()
		: (record.flags & RecordFlag::OfPreview);
	record.id = copy.key.id;
	record.date = DateTo(copy.key.date);
	record.serverDate = 0;
	record.gone = 0;
	if (!(record.flags & RecordFlag::FileGone)) {
		record.goneBy.clear();
	}
	record.changed = record.deleted = std::max(DateTo(copy.captured), 1);
	record.from = content.from ? PeerTo(*content.from) : PeerId();
	record.flags = (record.flags & kOwn) | preview | FactsTo(copy.flags);
	record.text = TextTo(content.text, self);
	record.described = content.described.value_or(QString());
	record.topicRootId = content.topic
		? ::MsgId(*content.topic)
		: kNoTopic;
	const auto &reply = content.reply;
	const auto other = reply
		&& reply->peer
		&& (*reply->peer != copy.key.peer);
	record.replyPeer = (other && reply->id)
		? PeerTo(*reply->peer)
		: PeerId();
	record.replyTo = (reply && reply->id && (!other || record.replyPeer))
		? ::MsgId(*reply->id)
		: (record.topicRootId != kNoTopic)
		? record.topicRootId
		: ::MsgId();
	record.postAuthor = content.author.value_or(QString());
	record.groupedId = content.group.value_or(0);
	record.forward = content.forward
		? std::make_optional(ForwardTo(*content.forward))
		: std::nullopt;
	record.views = DateTo(content.views.value_or(0));
	record.editDate = DateTo(content.edited.value_or(0));
	record.reactions = ReactionsTo(content.reactions);
	if (record.media.isEmpty()) {
		record.about = content.media;
		record.kind = content.media
			? UsageFrom(content.media->kind)
			: UsageKind::Text;
	}
}

namespace {

[[nodiscard]] MessageHistory::Version OtherText(
		const MessageHistory::Record &record,
		TimeId now) {
	const auto last = record.versions.empty()
		? TimeId()
		: record.versions.back().replaced;
	return {
		.text = record.text,
		.date = record.editDate ? record.editDate : record.date,
		.replaced = std::max(now, last + 1),
		.flags = VersionFlag::VersionOther,
		.described = record.described,
	};
}

} // namespace

void KeepOtherText(
		MessageHistory::Record &record,
		const Copy &copy,
		TimeId now) {
	const auto &came = copy.content.text.text;
	if (!record.deleted || record.text.text == came) {
		return;
	}
	auto &versions = record.versions;
	versions.erase(ranges::remove_if(versions, [&](
			const MessageHistory::Version &version) {
		return (version.flags & VersionFlag::VersionOther)
			&& (version.text.text == came);
	}), end(versions));
	const auto foreign = (record.flags & RecordFlag::Foreign);
	const auto own = ranges::any_of(versions, [](
			const MessageHistory::Version &version) {
		return (version.flags & VersionFlag::VersionOther)
			&& !(version.flags & VersionFlag::VersionForeign);
	});
	if (record.text.text.isEmpty() && (foreign || own)) {
		return;
	}
	auto kept = OtherText(record, now);
	kept.gone = record.gone;
	kept.goneBy = record.goneBy;
	if (foreign || own) {
		kept.flags |= VersionFlag::VersionForeign;
	}
	versions.push_back(std::move(kept));
}

void ReturnOwnText(
		MessageHistory::Record &record,
		TimeId now,
		const QStringList &by) {
	auto &versions = record.versions;
	const auto i = ranges::find_if(versions, [](
			const MessageHistory::Version &version) {
		return (version.flags & VersionFlag::VersionOther)
			&& !(version.flags & VersionFlag::VersionForeign);
	});
	if (i == end(versions)) {
		return;
	}
	auto other = OtherText(record, now);
	other.flags |= VersionFlag::VersionForeign;
	other.gone = now;
	other.goneBy = by;
	record.text = i->text;
	record.described = i->described;
	versions.erase(i);
	if (!other.text.empty()) {
		versions.push_back(std::move(other));
	}
}

void LoseCopy(
		MessageHistory::Record &record,
		TimeId now,
		const QStringList &by) {
	if (record.flags & RecordFlag::Foreign) {
		record.gone = now;
		record.goneBy = by;
	} else {
		ReturnOwnText(record, now, by);
		record.flags |= RecordFlag::Repeat | RecordFlag::FileRepeat;
		record.file = std::nullopt;
	}
	constexpr auto kOthers = quint32(VersionFlag::VersionForeign)
		| VersionFlag::VersionOther;
	for (auto &version : record.versions) {
		if ((version.flags & kOthers) == kOthers && !version.gone) {
			version.gone = now;
			version.goneBy = by;
		}
	}
}

bool TakeBack(MessageHistory::Record &record) {
	auto result = false;
	for (auto &version : record.versions) {
		if (!WaitsGone(record, version)) {
			continue;
		}
		result = true;
		version.goneBy.clear();
		const auto whole = (base::take(version.gone) != 0);
		if (version.flags & VersionFlag::VersionOther) {
			continue;
		} else if (whole) {
			version.flags &= ~quint32(VersionFlag::VersionForeign);
			version.flags |= VersionFlag::VersionRepeat;
		}
		version.flags &= ~quint32(VersionFlag::VersionFileGone);
		version.flags |= VersionFlag::VersionFileRepeat;
	}
	if (WaitsGone(record)) {
		result = true;
		record.goneBy.clear();
		if (base::take(record.gone)) {
			record.flags &= ~quint32(RecordFlag::Foreign);
			record.flags |= RecordFlag::Repeat;
		}
		record.flags &= ~quint32(RecordFlag::FileGone);
		record.flags |= RecordFlag::FileRepeat;
	}
	return result;
}

MessageHistory::Version VersionTo(const Version &version, UserId self) {
	return {
		.text = TextTo(version.text, self),
		.date = DateTo(version.date),
		.replaced = std::max(DateTo(version.captured), 1),
		.kind = (version.media
			? UsageFrom(version.media->kind)
			: UsageKind::Text),
		.flags = VersionFlag::VersionForeign,
		.about = version.media,
	};
}

UsageKind UsageFrom(MediaKind kind) {
	switch (kind) {
	case MediaKind::Photo: return UsageKind::Photo;
	case MediaKind::Video: return UsageKind::Video;
	case MediaKind::Round:
	case MediaKind::Voice: return UsageKind::Voice;
	case MediaKind::Music: return UsageKind::Music;
	case MediaKind::Gif: return UsageKind::Gif;
	case MediaKind::File:
	case MediaKind::Sticker: return UsageKind::File;
	}
	return UsageKind::File;
}

std::vector<MediaKind> KindsFrom(const std::vector<UsageKind> &kinds) {
	auto result = std::vector<MediaKind>();
	for (auto i = 0; i <= int(MediaKind::Sticker); ++i) {
		if (ranges::contains(kinds, UsageFrom(MediaKind(i)))) {
			result.push_back(MediaKind(i));
		}
	}
	return result;
}

std::vector<EraseMessages> Erasing(
		const Peer &peer,
		std::vector<MsgId> ids,
		std::optional<uint32> until) {
	SortUnique(ids);
	auto result = std::vector<EraseMessages>();
	InParts(ids, kIdsInRecord, [&](std::vector<MsgId> part) {
		result.push_back({ peer, std::move(part), base::take(until) });
	});
	return result;
}

std::vector<EraseVersions> Erasing(
		const Peer &peer,
		std::vector<VersionKey> keys) {
	SortUnique(keys);
	auto result = std::vector<EraseVersions>();
	if (!keys.empty()) {
		InParts(keys, kKeysInRecord, [&](std::vector<VersionKey> part) {
			result.push_back({ .peer = peer, .keys = std::move(part) });
		});
	}
	return result;
}

std::vector<EraseMedia> ErasingMedia(
		const Peer &peer,
		std::vector<MsgId> ids,
		std::vector<MediaKind> kinds,
		std::optional<uint32> until) {
	SortUnique(ids);
	SortUnique(kinds);
	auto result = std::vector<EraseMedia>();
	InParts(ids, kIdsInRecord, [&](std::vector<MsgId> part) {
		result.push_back({
			peer,
			std::move(part),
			kinds,
			base::take(until),
		});
	});
	return result;
}

} // namespace TGHub::Sync
