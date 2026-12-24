/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once
#include "tests/test_tghub_checks.hpp"
#include "tghub/tghub_sync_ghost.h"
#include "tghub/tghub_sync_translate.h"

#include <QtCore/QBuffer>

namespace crl {

// Asked for by lib_ui, never used here.
rpl::producer<> on_main_update_requests() {
	return rpl::never<>();
}

} // namespace crl

namespace TGHub {
namespace {

using namespace MessageHistory;

constexpr auto kSelf = UserId(5000);
constexpr auto kDate = TimeId(1'700'000'000);

[[nodiscard]] TextWithEntities Formatted() {
	return {
		QString::fromUtf8("\xF0\x9F\x98\x80 bold link name date code"),
		{
			{ EntityType::CustomEmoji, 0, 2, u"5368324170671202286"_q },
			{ EntityType::Blockquote, 0, 27, u"1"_q },
			{ EntityType::Bold, 3, 4 },
			{ EntityType::CustomUrl, 8, 4, u"https://example.com/"_q },
			{ EntityType::MentionName, 13, 4, u"77.0:5000"_q },
			{ EntityType::FormattedDate, 18, 4, u"1700000000:9"_q },
			{ EntityType::Pre, 23, 4, u"cpp"_q },
		},
	};
}

[[nodiscard]] Sync::Media Voice() {
	return {
		.kind = Sync::MediaKind::Voice,
		.size = 12'345,
		.mime = u"audio/ogg"_q,
		.durationMs = 2'500,
		.waveform = QByteArray("\x01\x02\x00\xFF", 4),
	};
}

// Everything the versions before the fifth had.
[[nodiscard]] Record Old() {
	auto result = Record{
		.id = 42,
		.date = kDate,
		.changed = kDate + 100,
		.deleted = kDate + 90,
		.from = peerFromUser(UserId(77)),
		.flags = RecordFlag::Out | RecordFlag::RowHidden,
		.text = Formatted(),
		.replyTo = 40,
		.topicRootId = 7,
		.postAuthor = u"Author"_q,
		.groupedId = 0xFEDCBA9876543210ULL,
		.media = QByteArray("media"),
		.kind = UsageKind::Voice,
		.reactions = { { u"+"_q, 0, 3 }, { QString(), 555, 1 } },
		.forward = Forward{
			.sender = peerFromChannel(ChannelId(88)),
			.date = kDate - 50,
			.originalId = 9,
			.postAuthor = u"Other"_q,
		},
		.views = 12,
		.editDate = kDate + 10,
	};
	result.stored.push_back({
		.key = { 1, 2 },
		.size = 5,
		.in = StoredIn::File,
		.kind = UsageKind::Voice,
	});
	result.versions.push_back({
		.text = { u"before"_q },
		.date = kDate,
		.replaced = kDate + 10,
		.media = QByteArray("other"),
		.kind = UsageKind::Photo,
		.reactions = { { u"-"_q, 0, 1 } },
	});
	return result;
}

// As the versions 1-4 wrote it, by the code of that time.
[[nodiscard]] QByteArray WriteOld(const Record &record, int version) {
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	const auto code = [](EntityType type) {
		switch (type) {
		case EntityType::CustomUrl: return 2;
		case EntityType::MentionName: return 7;
		case EntityType::CustomEmoji: return 8;
		case EntityType::Bold: return 15;
		case EntityType::Pre: return 21;
		case EntityType::Blockquote: return 22;
		case EntityType::FormattedDate: return 27;
		}
		return 0;
	};
	const auto text = [&](const TextWithEntities &text) {
		stream << text.text << quint32(text.entities.size());
		for (const auto &entity : text.entities) {
			stream
				<< qint32(code(entity.type()))
				<< qint32(entity.offset())
				<< qint32(entity.length())
				<< entity.data();
		}
	};
	const auto reactions = [&](const std::vector<SavedReaction> &list) {
		stream << quint32(list.size());
		for (const auto &reaction : list) {
			stream
				<< reaction.emoji
				<< quint64(reaction.custom)
				<< qint32(reaction.count);
		}
	};
	stream
		<< qint64(record.id.bare)
		<< qint32(record.date)
		<< qint32(record.changed)
		<< qint32(record.deleted)
		<< quint64(SerializePeerId(record.from))
		<< quint32(record.flags);
	text(record.text);
	stream
		<< qint64(record.replyTo.bare)
		<< qint64(record.topicRootId.bare)
		<< record.postAuthor
		<< quint64(record.groupedId)
		<< record.media
		<< quint32(record.versions.size());
	for (const auto &entry : record.versions) {
		text(entry.text);
		stream << qint32(entry.date) << qint32(entry.replaced);
		if (version > 2) {
			stream << entry.media << quint32(entry.kind) << qint32(0);
			reactions(entry.reactions);
		}
	}
	if (version > 1) {
		stream << quint32(record.kind) << quint32(record.stored.size());
		for (const auto &stored : record.stored) {
			stream
				<< quint64(stored.key.high)
				<< quint64(stored.key.low)
				<< qint64(stored.size);
			if (version > 2) {
				stream
					<< quint32(stored.in)
					<< quint32(stored.kind)
					<< qint32(stored.version);
			}
		}
	}
	if (version > 2) {
		reactions(record.reactions);
		const auto &forward = *record.forward;
		stream
			<< qint32(1)
			<< quint64(SerializePeerId(forward.sender))
			<< forward.senderName
			<< qint32(forward.date)
			<< qint64(forward.originalId.bare)
			<< forward.postAuthor
			<< forward.psaType
			<< quint64(SerializePeerId(forward.savedFromPeer))
			<< qint64(forward.savedFromMsgId.bare)
			<< quint64(SerializePeerId(forward.savedFromSender))
			<< forward.savedFromName
			<< qint32(forward.savedDate)
			<< qint32(0)
			<< qint32(0);
	}
	if (version > 3) {
		stream << qint32(record.views) << qint32(record.editDate);
	}
	stream << quint32(0x12345678);
	return result;
}

[[nodiscard]] std::optional<Record> Read(
		const QByteArray &bytes,
		quint32 version) {
	auto stream = QDataStream(bytes);
	stream.setVersion(QDataStream::Qt_5_1);
	auto result = ReadRecord(stream, version);
	auto after = quint32();
	stream >> after;
	return (after == 0x12345678 && stream.atEnd()) ? result : std::nullopt;
}

[[nodiscard]] QByteArray Write(const Record &record) {
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	WriteRecord(stream, record);
	stream << quint32(0x12345678);
	return result;
}

[[nodiscard]] QString OldFiles() {
	const auto old = Old();
	auto fourth = old;
	fourth.flags |= RecordFlag::ForwardsUnknown;
	CHECK_THAT(Read(WriteOld(old, 4), 4) == fourth);
	auto third = fourth;
	third.views = third.editDate = 0;
	CHECK_THAT(Read(WriteOld(old, 3), 3) == third);
	auto second = third;
	second.reactions.clear();
	second.forward = std::nullopt;
	second.stored[0].in = StoredIn::Cache;
	second.versions[0].media = QByteArray();
	second.versions[0].kind = UsageKind::Text;
	second.versions[0].reactions.clear();
	CHECK_THAT(Read(WriteOld(old, 2), 2) == second);
	auto first = second;
	first.kind = UsageKind::Text;
	first.stored.clear();
	CHECK_THAT(Read(WriteOld(old, 1), 1) == first);

	// Whether it was allowed isn't known: the others hear that it wasn't.
	const auto chat = peerFromChannel(ChannelId(88));
	CHECK_THAT(!(Sync::CopyFrom(chat, old)->flags & Sync::kFactNoForwards));
	CHECK_THAT(Sync::CopyFrom(chat, fourth)->flags & Sync::kFactNoForwards);
	auto edited = old;
	edited.deleted = 0;
	CHECK_THAT(Read(WriteOld(edited, 4), 4) == edited);

	// All of it was saved by this device, nothing is hidden.
	CHECK_THAT(!(old.flags & RecordFlag::Foreign));
	CHECK_THAT(IsShown(old) && IsShown(old.versions[0]));
	return QString();
}

[[nodiscard]] Record New() {
	auto result = Old();
	result.flags |= RecordFlag::NoForwards | RecordFlag::Repeat;
	result.serverDate = kDate + 2;
	result.described = u"Poll"_q;
	result.about = Voice();
	result.gone = kDate + 7;
	result.goneBy = { u"Pixel 8"_q, u"\u041F\u041A"_q };
	result.file = Sync::File{
		.target = Sync::TargetCopy{ { { Sync::PeerKind::User, 7 }, 1, 2 } },
		.blob = { 1, 2, 3 },
		.size = 12'345,
		.content = { 4, 5, 6 },
	};
	result.versions[0].flags = VersionFlag::VersionForeign;
	result.versions[0].described = u"Place"_q;
	result.versions[0].about = Voice();
	result.versions[0].goneBy = { u"Pixel 8"_q };
	return result;
}

[[nodiscard]] QString NewFiles() {
	const auto record = New();
	const auto bytes = Write(record);
	CHECK_THAT(Read(bytes, kChatVersion) == record);
	CHECK_THAT(Read(Write(Old()), kChatVersion) == Old());
	for (auto size = 0; size < bytes.size() - 4; ++size) {
		CHECK_THAT(!Read(bytes.first(size), kChatVersion));
	}

	auto elsewhere = New();
	elsewhere.replyPeer = peerFromChannel(ChannelId(5));
	CHECK_THAT(Read(Write(elsewhere), kChatVersion) == elsewhere);

	// The sixth version didn't have the names of the devices, the fifth one
	// nor the chat of the reply at the end.
	const auto sixth = [](Record record) {
		record.goneBy = { u"mark"_q };
		auto mark = QByteArray();
		auto stream = QDataStream(&mark, QIODevice::WriteOnly);
		stream.setVersion(QDataStream::Qt_5_1);
		stream << record.goneBy;
		for (auto &version : record.versions) {
			version.goneBy = record.goneBy;
		}
		return Write(record).replace(mark, QByteArray());
	};
	const auto fifth = [&](const Record &record) {
		auto bytes = sixth(record);
		bytes.remove(bytes.size() - 12, 8);
		return Read(bytes, 5);
	};
	auto unnamed = record;
	unnamed.goneBy.clear();
	unnamed.versions[0].goneBy.clear();
	CHECK_THAT(Read(sixth(record), 6) == unnamed);
	CHECK_THAT(fifth(record) == unnamed);
	elsewhere.replyTo = 1000; // Later than the message itself.
	const auto unknown = fifth(elsewhere);
	CHECK_THAT(unknown && !unknown->replyTo && !unknown->replyPeer);

	const auto hidden = base::flat_set<Hidden>{
		{ .id = 5, .date = kDate },
		{ .id = 5, .date = kDate, .version = kDate + 1, .text = { 9, 8 } },
	};
	auto written = QByteArray();
	{
		auto stream = QDataStream(&written, QIODevice::WriteOnly);
		WriteHidden(stream, hidden);
	}
	auto stream = QDataStream(written);
	CHECK_THAT(ReadHidden(stream) == hidden);
	CHECK_THAT(stream.status() == QDataStream::Ok);
	auto torn = QDataStream(written.first(written.size() - 1));
	CHECK_THAT(ReadHidden(torn).size() == 1);
	CHECK_THAT(torn.status() != QDataStream::Ok); // It isn't all of them.
	return QString();
}

[[nodiscard]] QString Chats() {
	using namespace Sync;
	const auto user = peerFromUser(UserId(77));
	const auto group = peerFromChat(ChatId(77));
	const auto channel = peerFromChannel(ChannelId(1'234'567'890'123ULL));
	for (const auto id : { user, group, channel }) {
		CHECK_THAT(PeerTo(*PeerFrom(id)) == id && Travels(id, kSelf));
	}
	CHECK_THAT(PeerFrom(user)->kind == PeerKind::User);
	CHECK_THAT(PeerFrom(group)->kind == PeerKind::Group);
	CHECK_THAT(PeerFrom(channel)->kind == PeerKind::Channel);
	CHECK_THAT(!PeerFrom(PeerId()) && !PeerFrom(PeerId(FakeChatId(5))));
	CHECK_THAT(!PeerTo({ PeerKind::User, 1ULL << 48 }));
	for (const auto id : { 777000ULL, 489000ULL, 93372553ULL, 5000ULL }) {
		CHECK_THAT(!Travels(peerFromUser(UserId(id)), kSelf));
	}
	CHECK_THAT(Travels(peerFromChannel(ChannelId(777000)), kSelf));
	return QString();
}

[[nodiscard]] QString Texts() {
	using namespace Sync;
	const auto there = TextFrom(Formatted());
	CHECK_THAT(there.entities.size() == 7);
	CHECK_THAT(there.entities[0].offset == 0
		&& there.entities[0].length == 2
		&& there.entities[0].kind == EntityKind::CustomEmoji);
	const auto back = TextTo(there, kSelf);
	CHECK_THAT(back == Formatted());

	const auto local = TextWithEntities{ u"0123456789"_q, {
		{ EntityType::Semibold, 0, 1 },
		{ EntityType::CustomUrl, 1, 1, u"internal:do"_q },
		{ EntityType::Bold, 5, 6 },
		{ EntityType::Italic, 4, 1 },
		{ EntityType::Bold, 4, 1 },
		{ EntityType::Bold, 4, 1 },
	} };
	const auto sorted = TextFrom(local).entities;
	CHECK_THAT(sorted.size() == 2
		&& sorted[0].kind == EntityKind::Bold
		&& sorted[1].kind == EntityKind::Italic);

	// What another device sends does nothing here by itself.
	const auto bad = [](Entity entity) {
		entity.length = entity.length ? entity.length : 1;
		return TextTo({ u"text"_q, { entity } }, kSelf).entities.empty();
	};
	CHECK_THAT(bad({ .kind = EntityKind::TextUrl, .text = u"internal:a"_q }));
	CHECK_THAT(bad({ .kind = EntityKind::TextUrl, .text = u"INTERNAL:a"_q }));
	CHECK_THAT(bad({
		.kind = EntityKind::TextUrl,
		.text = u"tghub-sync://join?h=a"_q,
	}));
	CHECK_THAT(bad({ .kind = EntityKind::TextUrl }));
	CHECK_THAT(bad({ .kind = EntityKind::MentionName }));
	CHECK_THAT(bad({ .kind = EntityKind::CustomEmoji }));
	CHECK_THAT(bad({
		.kind = EntityKind::FormattedDate,
		.id = 1,
		.text = u"64"_q,
	}));
	CHECK_THAT(bad({ .length = 5 }));
	CHECK_THAT(bad({ .offset = 0xFFFFFFFF, .length = 0xFFFFFFFF }));
	return QString();
}

[[nodiscard]] std::optional<Sync::Copy> Sent(const Sync::Copy &copy) {
	return Sync::Decode<Sync::Copy>(Sync::Encode(copy));
}

[[nodiscard]] QString Copies() {
	using namespace Sync;
	const auto chat = peerFromChannel(ChannelId(99));
	auto record = New();
	const auto copy = CopyFrom(chat, record);
	CHECK_THAT(copy && Sent(*copy) == copy);
	CHECK_THAT(copy->key == (MsgKey{ *PeerFrom(chat), kDate + 2, 42 }));
	CHECK_THAT(copy->captured == kDate + 90);
	CHECK_THAT(copy->flags
		== (kFactDeleted | kFactNoForwards | kFactOutgoing));
	CHECK_THAT(copy->content.topic == 7 && copy->content.reply->id == 40);
	CHECK_THAT(copy->content.described == u"Poll"_q);
	CHECK_THAT(copy->content.media == Voice());

	// On another device: the same, but for what is of this device only.
	auto other = Record{ .flags = RecordFlag::Foreign };
	Apply(other, *copy, kSelf);
	auto expected = record;
	expected.flags = (record.flags | RecordFlag::Foreign)
		& ~(RecordFlag::Repeat | RecordFlag::RowHidden);
	expected.date = expected.serverDate;
	expected.serverDate = 0;
	expected.changed = expected.deleted;
	expected.media = QByteArray();
	expected.versions.clear();
	expected.stored.clear();
	expected.file = std::nullopt;
	expected.gone = 0;
	expected.goneBy.clear();
	CHECK_THAT(other == expected);
	CHECK_THAT(CopyFrom(chat, other) == copy);

	// And here, when it comes back joined.
	auto joined = record;
	joined.flags |= RecordFlag::Erased;
	joined.gone = kDate;
	CHECK_THAT(!IsShown(joined));
	Apply(joined, *copy, kSelf);
	CHECK_THAT((joined.flags & RecordFlag::Erased) && !joined.gone);
	joined.flags &= ~quint32(RecordFlag::Erased);
	CHECK_THAT(IsShown(joined));
	CHECK_THAT(joined.versions == record.versions
		&& joined.media == record.media
		&& joined.stored == record.stored
		&& joined.file == record.file
		&& joined.flags == record.flags);
	CHECK_THAT(CopyFrom(chat, joined) == copy);

	record.topicRootId = 1;
	record.replyTo = 0;
	const auto plain = CopyFrom(chat, record);
	CHECK_THAT(!plain->content.topic && !plain->content.reply);
	Apply(other, *plain, kSelf);
	CHECK_THAT(other.topicRootId == ::MsgId(1) && !other.replyTo);
	record.replyTo = record.topicRootId = 7;
	const auto first = CopyFrom(chat, record);
	CHECK_THAT(first->content.topic == 7 && !first->content.reply);
	Apply(other, *first, kSelf);
	CHECK_THAT(other.topicRootId == ::MsgId(7) && other.replyTo == 7);

	auto nameless = record;
	nameless.deleted = 0;
	CHECK_THAT(!CopyFrom(chat, nameless));
	nameless = record;
	nameless.id = -5;
	CHECK_THAT(!CopyFrom(chat, nameless));
	CHECK_THAT(!CopyFrom(PeerId(), record));
	return QString();
}

[[nodiscard]] QString Facts() {
	using namespace Sync;
	const auto chat = peerFromUser(UserId(99));
	const auto facts = [&](quint32 flags) {
		auto record = New();
		record.flags = flags;
		return CopyFrom(chat, record)->flags;
	};
	const auto burned = kFactBurned | kFactSelfDestruct;
	CHECK_THAT(facts(0) == kFactDeleted);
	CHECK_THAT(facts(RecordFlag::Burned) == (burned | kFactViewed));
	CHECK_THAT(facts(RecordFlag::Burned | RecordFlag::BurnedUnsent)
		== (burned | kFactDeleted));
	CHECK_THAT(facts(RecordFlag::Burned | RecordFlag::BurnedRemoved)
		== (burned | kFactDeleted | kFactViewed));
	CHECK_THAT(facts(RecordFlag::KeptByMe | RecordFlag::Post)
		== (kFactDeleted | kFactKeptByMe | kFactPost));
	for (auto value = uint32(); value != 256; ++value) {
		auto record = Record();
		auto copy = *CopyFrom(chat, New());
		copy.flags = value;
		Apply(record, copy, kSelf);
		const auto known = CopyFrom(chat, record)->flags;
		const auto deleted = (value & kFactDeleted) != 0;
		CHECK_THAT(((known ^ value) & (kFactKeptByMe
			| kFactNoForwards
			| kFactBurned
			| kFactOutgoing
			| kFactPost)) == 0);
		CHECK_THAT((known & kFactSelfDestruct)
			|| !(value & kFactSelfDestruct));
		CHECK_THAT(!deleted || (known & kFactDeleted));
		if (value & kFactBurned) {
			CHECK_THAT(deleted == WasDeleted(record));
			CHECK_THAT(!deleted || !((known ^ value) & kFactViewed));
		}
	}
	return QString();
}

// None of the three facts implies another.
[[nodiscard]] QString OnlyBurned() {
	using namespace Sync;
	const auto chat = peerFromUser(UserId(99));
	CHECK_THAT(IsCopy(kFactBurned));
	CHECK_THAT(IsCopy(kFactDeleted) && IsCopy(kFactViewed));
	CHECK_THAT(!IsCopy(0) && !IsCopy(kFactKeptByMe | kFactOutgoing));

	auto copy = *CopyFrom(chat, New());
	copy.flags = kFactBurned | kFactSelfDestruct;
	auto record = Record{ .flags = RecordFlag::Foreign };
	Apply(record, copy, kSelf);
	CHECK_THAT(IsShown(record) && !WasDeleted(record));
	CHECK_THAT(CopyFrom(chat, record) == copy); // Nor is it made up.

	copy.flags |= kFactViewed;
	Apply(record, copy, kSelf);
	CHECK_THAT(CopyFrom(chat, record) == copy && !WasDeleted(record));
	copy.flags |= kFactDeleted;
	Apply(record, copy, kSelf);
	CHECK_THAT(CopyFrom(chat, record) == copy && WasDeleted(record));
	return QString();
}

[[nodiscard]] QString Protected() {
	using namespace Sync;
	const auto chat = peerFromUser(UserId(99));
	auto record = New();
	auto copy = *CopyFrom(chat, record);
	record.flags = RecordFlag::NoForwards | RecordFlag::SelfDestruct;
	copy.flags = kFactDeleted;
	Apply(record, copy, kSelf);
	CHECK_THAT(CopyFrom(chat, record)->flags
		== (kFactDeleted | kFactNoForwards | kFactSelfDestruct));

	record.flags = 0;
	copy.flags = kFactDeleted | kFactNoForwards | kFactSelfDestruct;
	Apply(record, copy, kSelf);
	CHECK_THAT(CopyFrom(chat, record) == copy);
	return QString();
}

[[nodiscard]] QString Replies() {
	using namespace Sync;
	const auto chat = peerFromChannel(ChannelId(99));
	const auto other = peerFromChannel(ChannelId(5));
	auto record = New();
	const auto sent = [&] {
		return CopyFrom(chat, record)->content.reply;
	};
	const auto came = [&](std::optional<Reply> reply, uint32 topic) {
		auto copy = *CopyFrom(chat, New());
		copy.content.reply = std::move(reply);
		copy.content.topic = topic
			? std::make_optional(topic)
			: std::nullopt;
		auto result = Record{ .flags = RecordFlag::Foreign };
		Apply(result, copy, kSelf);
		return result;
	};
	const auto here = Reply{ .id = 40 };
	const auto there = Reply{ .peer = PeerFrom(other), .id = 40 };
	for (const auto topic : { 1, 7 }) {
		record.topicRootId = topic;
		record.replyPeer = PeerId();
		CHECK_THAT(sent() == here);
		record.replyPeer = chat;
		CHECK_THAT(sent() == here);
		record.replyPeer = other;
		CHECK_THAT(sent() == there);

		const auto back = came(there, topic);
		CHECK_THAT(back.replyPeer == other && back.replyTo == 40);
		CHECK_THAT(CopyFrom(chat, back)->content.reply == there);
	}
	// The number is that of the topic, but in another chat.
	record.replyTo = 7;
	CHECK_THAT(sent() == (Reply{ .peer = PeerFrom(other), .id = 7 }));
	// A chat that has no name for the others: nothing, not the number.
	record.replyPeer = PeerId(FakeChatId(5));
	CHECK_THAT(!sent());

	const auto same = came(Reply{ .peer = PeerFrom(chat), .id = 40 }, 0);
	CHECK_THAT(!same.replyPeer && same.replyTo == 40);
	const auto bad = came(Reply{ .peer = Peer{}, .id = 40 }, 0);
	CHECK_THAT(!bad.replyPeer && !bad.replyTo);

	// The topic 1 is no reply to the message 1.
	for (const auto topic : { 0, 1 }) {
		const auto general = came(std::nullopt, topic);
		CHECK_THAT(!general.replyTo && !general.replyPeer);
		CHECK_THAT(general.topicRootId == ::MsgId(1));
		CHECK_THAT(!CopyFrom(chat, general)->content.topic);
		CHECK_THAT(!CopyFrom(chat, general)->content.reply);
	}
	// But there may be a real one.
	const auto first = came(Reply{ .id = 1 }, 0);
	CHECK_THAT(first.replyTo == 1);
	CHECK_THAT(CopyFrom(chat, first)->content.reply == (Reply{ .id = 1 }));
	return QString();
}

[[nodiscard]] QString Previews() {
	using namespace Sync;
	const auto chat = peerFromUser(UserId(99));
	auto record = New();
	CHECK_THAT(CopyFrom(chat, record)->content.media);
	record.flags |= RecordFlag::OfPreview;
	const auto copy = *CopyFrom(chat, record);
	CHECK_THAT(!copy.content.media);

	auto &version = record.versions[0];
	CHECK_THAT(VersionFrom(chat, record, version)->media);
	const auto key = KeyFrom(chat, record, version);
	version.flags |= VersionFlag::VersionOfPreview;
	CHECK_THAT(!VersionFrom(chat, record, version)->media);
	CHECK_THAT(KeyFrom(chat, record, version) == key);

	// It stays while the picture is here, and no longer.
	Apply(record, copy, kSelf);
	CHECK_THAT(record.flags & RecordFlag::OfPreview);
	record.media = QByteArray();
	auto full = copy;
	full.content.media = Voice();
	Apply(record, full, kSelf);
	CHECK_THAT(CopyFrom(chat, record)->content.media == Voice());
	return QString();
}

[[nodiscard]] QString Versions() {
	using namespace Sync;
	const auto chat = peerFromUser(UserId(99));
	auto record = New();
	auto &version = record.versions[0];
	version.described = QString();
	version.about = std::nullopt;
	const auto there = VersionFrom(chat, record, version);
	CHECK_THAT(there && Decode<Sync::Version>(Encode(*there)) == there);
	CHECK_THAT(there->date == kDate && there->captured == kDate + 10);
	const auto key = KeyFrom(*there);
	CHECK_THAT(key == KeyFrom(chat, record, version));

	// The hash of "before", as every device counts it.
	const auto hash = QByteArray::fromHex(
		"6db7d803e74f1ffa7d8f5adc0bf95b3e");
	CHECK_THAT(hash.size() == int(key.text.size())
		&& !memcmp(hash.constData(), key.text.data(), hash.size()));

	const auto back = VersionTo(*there, kSelf);
	CHECK_THAT(back.text == version.text
		&& back.date == version.date
		&& back.replaced == version.replaced
		&& back.flags == VersionFlag::VersionForeign);
	CHECK_THAT(KeyFrom(chat, record, back) == key);
	return QString();
}

[[nodiscard]] QString Erasures() {
	using namespace Sync;
	const auto peer = Peer{ PeerKind::Channel, 5 };
	auto ids = std::vector<Sync::MsgId>();
	for (auto i = 450; i != 0; --i) {
		ids.push_back({ uint32(kDate), uint32(i) });
		ids.push_back({ uint32(kDate), uint32(i) });
	}
	const auto parts = Erasing(peer, ids, uint32(kDate));
	CHECK_THAT(parts.size() == 3);
	CHECK_THAT(parts[0].until == kDate && !parts[1].until);
	auto count = 0;
	for (const auto &part : parts) {
		CHECK_THAT(Encode(Body(BodyEraseMessages{ part })).size() < 3072);
		CHECK_THAT(ranges::is_sorted(part.ids));
		count += int(part.ids.size());
	}
	CHECK_THAT(count == 450);
	const auto all = Erasing(
		peer,
		std::vector<Sync::MsgId>(),
		uint32(kDate));
	CHECK_THAT(all.size() == 1 && all[0].until == kDate);

	auto keys = std::vector<VersionKey>();
	for (auto i = 0; i != 130; ++i) {
		keys.push_back({
			{ peer, uint32(kDate), 0xFFFFFFFF },
			uint32(kDate + i),
		});
	}
	const auto versions = Erasing(peer, keys);
	CHECK_THAT(versions.size() == 3);
	for (const auto &part : versions) {
		CHECK_THAT(Encode(Body(BodyEraseVersions{ part })).size() < 3072);
	}
	CHECK_THAT(Erasing(peer, std::vector<VersionKey>()).empty());
	CHECK_THAT(KindsFrom({ UsageKind::Voice, UsageKind::Photo })
		== (std::vector{
			Sync::MediaKind::Photo,
			Sync::MediaKind::Round,
			Sync::MediaKind::Voice,
		}));
	return QString();
}

[[nodiscard]] QString OtherTexts() {
	using namespace Sync;
	const auto chat = peerFromUser(UserId(99));
	const auto now = kDate + 1000;
	auto record = New();
	record.versions.clear();
	record.flags = 0; // Saved here, neither foreign nor erased.
	record.gone = 0;
	const auto own = record.text;
	const auto same = *CopyFrom(chat, record);

	KeepOtherText(record, same, now);
	CHECK_THAT(record.versions.empty());

	auto other = same;
	other.content.text = Sync::Text{ .text = u"another text"_q };
	for (auto i = 0; i != 2; ++i) { // It may come twice.
		KeepOtherText(record, other, now);
		Apply(record, other, kSelf);
		CHECK_THAT(record.text.text == u"another text"_q);
		CHECK_THAT(record.versions.size() == 1);
		CHECK_THAT(record.versions[0].text == own);
		CHECK_THAT(record.versions[0].flags == VersionFlag::VersionOther);
		CHECK_THAT(HasShownVersions(record));
	}

	// A third one: all are kept, each with its own time.
	auto third = same;
	third.content.text = Sync::Text{ .text = u"third"_q };
	KeepOtherText(record, third, now);
	Apply(record, third, kSelf);
	CHECK_THAT(record.versions.size() == 2);
	CHECK_THAT(record.versions[1].text.text == u"another text"_q);
	CHECK_THAT(record.versions[1].replaced > record.versions[0].replaced);

	// The same after it was written to the disk.
	auto bytes = QByteArray();
	{
		auto stream = QDataStream(&bytes, QIODevice::WriteOnly);
		WriteRecord(stream, record);
	}
	{
		auto stream = QDataStream(bytes);
		const auto read = ReadRecord(stream, kChatVersion);
		CHECK_THAT(read && read->versions.size() == 2);
		CHECK_THAT(read->versions[0].flags == VersionFlag::VersionOther);
	}

	// The device that brought them is taken back.
	ReturnOwnText(record, now + 5);
	CHECK_THAT(record.text == own);
	CHECK_THAT(CountGone(record) == 1);
	CHECK_THAT(record.versions.back().text.text == u"third"_q);
	CHECK_THAT(!IsShown(record.versions.back()));

	// The same comes once more from another one: it is shown again.
	KeepOtherText(record, third, now + 6);
	Apply(record, third, kSelf);
	CHECK_THAT(CountGone(record) == 0 && record.text.text == u"third"_q);
	CHECK_THAT(ranges::count_if(record.versions, [&](const auto &entry) {
		return entry.text == own;
	}) == 1);

	// So is a whole copy that was hidden.
	record.gone = now;
	Apply(record, third, kSelf);
	CHECK_THAT(CountGone(record) == 0 && IsShown(record));

	// A message that is still there has no copy yet.
	auto alive = New();
	alive.versions.clear();
	alive.deleted = 0;
	KeepOtherText(alive, other, now);
	CHECK_THAT(alive.versions.empty());
	return QString();
}

// A device was disconnected, and what it had written doesn't count any more.
[[nodiscard]] QString LostAndBack() {
	using namespace Sync;
	const auto now = kDate + 1000;
	const auto by = QStringList{ u"Pixel 8"_q, u"iPad"_q };
	const auto chat = peerFromChannel(ChannelId(88));
	const auto file = New().file;
	constexpr auto kPassed = quint32(RecordFlag::Repeat)
		| RecordFlag::FileRepeat;

	// Saved here: it stays, and is passed once more with its file.
	auto own = New();
	own.versions.clear();
	own.flags = 0;
	own.gone = 0;
	own.goneBy.clear();
	const auto saved = own;
	LoseCopy(own, now, by);
	CHECK_THAT(IsShown(own) && !CountGone(own) && !own.file);
	CHECK_THAT(own.flags == kPassed && own.text == saved.text);
	CHECK_THAT(!TakeBack(own));

	// Of that device alone: hidden with all its texts, and all come back as
	// if they had been saved here. The file is still known.
	auto foreign = saved;
	foreign.flags = RecordFlag::Foreign;
	auto other = *CopyFrom(chat, saved);
	other.content.text = Sync::Text{ .text = u"another text"_q };
	KeepOtherText(foreign, other, now);
	Apply(foreign, other, kSelf);
	CHECK_THAT(HasShownVersions(foreign));
	for (auto i = 0; i != 2; ++i) { // It may come twice.
		LoseCopy(foreign, now, by);
		CHECK_THAT(!IsShown(foreign) && !HasShownVersions(foreign));
		CHECK_THAT(CountGone(foreign) == 2 && foreign.goneBy == by);
		CHECK_THAT(foreign.versions[0].goneBy == by);
	}
	CHECK_THAT(Read(Write(foreign), kChatVersion) == foreign);
	auto back = foreign;
	CHECK_THAT(TakeBack(back));
	CHECK_THAT(IsShown(back) && HasShownVersions(back));
	CHECK_THAT(!CountGone(back) && back.goneBy.isEmpty());
	CHECK_THAT(back.flags == kPassed && back.file == file);
	CHECK_THAT(back.text.text == u"another text"_q);
	// The other text is only of this device, it isn't passed.
	CHECK_THAT(back.versions[0].flags
		== (quint32(VersionFlag::VersionForeign)
			| VersionFlag::VersionOther));
	CHECK_THAT(!TakeBack(back));

	// Another device has it too: what it says is shown.
	auto again = foreign;
	Apply(again, other, kSelf);
	CHECK_THAT(IsShown(again) && again.goneBy.isEmpty());

	// Erased meanwhile: nothing to decide, and it doesn't come back.
	auto erased = foreign;
	erased.flags |= RecordFlag::Erased;
	const auto was = erased;
	CHECK_THAT(!CountGone(erased) && !TakeBack(erased) && erased == was);

	// Only the file.
	auto fileOnly = saved;
	fileOnly.flags = RecordFlag::Foreign | RecordFlag::FileGone;
	fileOnly.goneBy = by;
	CHECK_THAT(IsShown(fileOnly) && CountGone(fileOnly) == 1);
	Apply(fileOnly, other, kSelf); // The message comes, not the file.
	CHECK_THAT(CountGone(fileOnly) == 1 && fileOnly.goneBy == by);
	CHECK_THAT(TakeBack(fileOnly) && !CountGone(fileOnly));
	CHECK_THAT(fileOnly.flags & RecordFlag::Foreign);
	CHECK_THAT((fileOnly.flags & kPassed) == RecordFlag::FileRepeat);
	CHECK_THAT(fileOnly.file == file);

	// A version, whole and then only its file.
	auto versions = saved;
	versions.versions = { New().versions[0], New().versions[0] };
	versions.versions[0].gone = now;
	versions.versions[1].flags |= VersionFlag::VersionFileGone;
	CHECK_THAT(CountGone(versions) == 2 && HasShownVersions(versions));
	CHECK_THAT(TakeBack(versions) && !CountGone(versions));
	CHECK_THAT(versions.versions[0].flags
		== (quint32(VersionFlag::VersionRepeat)
			| VersionFlag::VersionFileRepeat));
	CHECK_THAT(versions.versions[1].flags
		== (quint32(VersionFlag::VersionForeign)
			| VersionFlag::VersionFileRepeat));

	// This device had saved a picture without a word. The words of the
	// disconnected one are hidden, not passed as its own.
	auto silent = saved;
	silent.text = {};
	silent.described = QString();
	KeepOtherText(silent, other, now);
	Apply(silent, other, kSelf);
	CHECK_THAT(!HasShownVersions(silent)); // Nothing to be read there.
	LoseCopy(silent, now, by);
	CHECK_THAT(silent.text.text.isEmpty() && CountGone(silent) == 1);
	CHECK_THAT(silent.versions.size() == 1);
	CHECK_THAT(silent.versions[0].text.text == u"another text"_q);

	// Two others came after the own text: both are hidden.
	auto two = saved;
	auto third = other;
	third.content.text = Sync::Text{ .text = u"third"_q };
	for (const auto &copy : { other, third }) {
		KeepOtherText(two, copy, now);
		Apply(two, copy, kSelf);
	}
	LoseCopy(two, now, by);
	CHECK_THAT(two.text == saved.text && CountGone(two) == 2);
	CHECK_THAT(!HasShownVersions(two));
	return QString();
}

[[nodiscard]] Stored FileOf(TimeId version, uint64 id, bool sync) {
	return {
		.key = { 1, sync ? (id | kFromSync) : id },
		.size = 5,
		.in = StoredIn::File,
		.kind = UsageKind::Voice,
		.version = version,
	};
}

// The device isn't connected any more.
[[nodiscard]] QString Leaving() {
	auto record = New();
	record.flags = quint32(RecordFlag::NoForwards) | RecordFlag::Repeat;
	record.gone = 0;
	record.goneBy.clear();
	record.versions = { New().versions[0], New().versions[0] };
	auto &first = record.versions[0];
	auto &second = record.versions[1];
	first.flags = second.flags = 0;
	first.gone = second.gone = 0;
	first.goneBy.clear();
	second.goneBy.clear();
	second.replaced = first.replaced + 5;
	record.stored = {
		FileOf(0, 1, false),
		FileOf(first.replaced, 2, false),
		FileOf(second.replaced, 3, true),
	};
	const auto clean = [&] {
		auto result = record;
		result.flags = RecordFlag::NoForwards;
		result.file = std::nullopt;
		for (auto &version : result.versions) {
			version.file = std::nullopt;
		}
		return result;
	}();
	CHECK_THAT(CountErased(record) == 0);
	for (const auto drop : { false, true }) { // Nothing was erased.
		auto left = record;
		CHECK_THAT(LeaveSync(left, drop) && left == clean);
		CHECK_THAT(LeaveSync(left, drop) && left == clean);
	}

	// Another device has erased the message, a version, the media.
	auto erased = record;
	erased.flags |= quint32(RecordFlag::Erased) | RecordFlag::MediaErased;
	erased.versions[0].flags |= VersionFlag::VersionErased;
	CHECK_THAT(CountErased(erased) == 1 && !IsShown(erased));
	auto left = erased;
	CHECK_THAT(LeaveSync(left, false) && left == clean && IsShown(left));
	CHECK_THAT(!LeaveSync(erased, true));

	auto partly = record;
	partly.flags |= RecordFlag::MediaErased;
	partly.versions[0].flags |= VersionFlag::VersionErased;
	partly.versions[1].flags |= VersionFlag::VersionMediaErased;
	CHECK_THAT(CountErased(partly) == 3);
	left = partly;
	CHECK_THAT(LeaveSync(left, false) && left == clean);
	left = partly;
	CHECK_THAT(LeaveSync(left, true) && IsShown(left));
	CHECK_THAT(left.stored.empty() && left.media.isEmpty());
	CHECK_THAT(left.flags & RecordFlag::MediaRemoved);
	CHECK_THAT(left.versions.size() == 1 && left.versions[0].mediaRemoved);

	// Only versions, and none is left.
	auto edits = record;
	edits.deleted = 0;
	for (auto &version : edits.versions) {
		version.flags |= VersionFlag::VersionErased;
	}
	left = edits;
	CHECK_THAT(LeaveSync(left, false) && left.versions == clean.versions);
	CHECK_THAT(!LeaveSync(edits, true));

	// Of another device: its own now. What I had cleared there isn't shown
	// as deleted by others, but it isn't deleted either.
	auto foreign = record;
	foreign.flags |= RecordFlag::Foreign;
	left = foreign;
	CHECK_THAT(LeaveSync(left, true) && left == clean);
	foreign.flags |= RecordFlag::OwnCleared;
	for (const auto drop : { false, true }) {
		left = foreign;
		CHECK_THAT(LeaveSync(left, drop) && !IsShown(left));
		CHECK_THAT(left.text == clean.text && left.stored == clean.stored);
	}

	// What waits for a decision goes on waiting.
	auto gone = foreign;
	gone.flags = RecordFlag::Foreign;
	gone.gone = kDate + 9;
	CHECK_THAT(LeaveSync(gone, true) && CountGone(gone) == 1);
	return QString();
}

// Saved while the file couldn't be read.
[[nodiscard]] QString Uniting() {
	auto file = Old();
	file.stored.push_back(FileOf(file.versions[0].replaced, 2, false));

	// The message was edited there, now it is deleted.
	auto was = file;
	was.deleted = 0;
	auto now = Record{ .id = file.id, .date = file.date };
	now.deleted = now.changed = kDate + 500;
	now.text = { u"last"_q };
	now.stored = { FileOf(0, 9, false) };
	Unite(now, Record(was));
	CHECK_THAT(now.text.text == u"last"_q && now.deleted == kDate + 500);
	CHECK_THAT(now.versions == file.versions);
	CHECK_THAT(now.stored.size() == 1 + file.stored.size());

	// Once more changes nothing.
	const auto same = now;
	Unite(now, Record(was));
	CHECK_THAT(now == same);

	// The copy is in the file, a version was saved now, in the same second.
	now = Record{ .id = file.id, .date = file.date };
	now.versions.push_back({
		.text = { u"another"_q },
		.date = kDate,
		.replaced = file.versions[0].replaced,
	});
	now.stored = { FileOf(file.versions[0].replaced, 7, false) };
	Unite(now, Record(file));
	CHECK_THAT(now.deleted == file.deleted && now.text == file.text);
	CHECK_THAT(now.versions.size() == 2);
	CHECK_THAT(now.versions[0] == file.versions[0]);
	CHECK_THAT(now.versions[1].replaced == file.versions[0].replaced + 1);
	CHECK_THAT(ranges::contains(
		now.stored,
		FileOf(file.versions[0].replaced + 1, 7, false)));
	CHECK_THAT(ranges::contains(
		now.stored,
		FileOf(file.versions[0].replaced, 2, false)));
	return QString();
}

constexpr auto kReads = Ghost::Option::DontReadMessages;
constexpr auto kOnline = Ghost::Option::DontSendOnline;
constexpr auto kTyping = Ghost::Option::DontSendTyping;

[[nodiscard]] Ghost::Options AllOptions() {
	auto result = Ghost::Options();
	for (const auto option : Ghost::kAllOptions) {
		result |= option;
	}
	return result;
}

[[nodiscard]] QString GhostPasses() {
	using namespace Sync;
	const auto off = Ghost::Settings();
	const auto on = Ghost::Settings{ .options = AllOptions() };

	// On, and on again after "only on this device": passed both times.
	for (auto i = 0; i != 2; ++i) {
		CHECK_THAT(PassedFrom(off, on, false, true)
			== (GhostPassed{ .on = AllOptions() }));
		CHECK_THAT(PassedFrom(on, off, false, true) == GhostPassed());
	}
	CHECK_THAT(PassedFrom(on, off, true, true)
		== (GhostPassed{ .off = AllOptions() }));

	// The switch completes what was on in part, and says all of it.
	auto part = off;
	part.options = kReads;
	CHECK_THAT(PassedFrom(part, on, false, true).on == AllOptions());
	CHECK_THAT(PassedFrom(part, on, false, false).on
		== (AllOptions() & ~Ghost::Options(kReads)));
	CHECK_THAT(PassedFrom(part, off, true, true).off == kReads);

	// A single option says only itself.
	CHECK_THAT(PassedFrom(off, part, false, false)
		== (GhostPassed{ .on = kReads }));
	CHECK_THAT(PassedFrom(part, off, false, false) == GhostPassed());
	CHECK_THAT(PassedFrom(part, off, true, false)
		== (GhostPassed{ .off = kReads }));

	// What the switch leaves alone isn't passed by it.
	auto locked = off;
	locked.locked = kTyping;
	auto unlocked = locked;
	unlocked.options = AllOptions() & ~Ghost::Options(kTyping);
	CHECK_THAT(PassedFrom(locked, unlocked, false, true).on
		== unlocked.options);
	CHECK_THAT(PassedFrom(on, on, true, false) == GhostPassed());
	return QString();
}

[[nodiscard]] QString GhostComes() {
	using namespace Sync;
	const auto on = Ghost::Settings{ .options = AllOptions() };

	// Off waits for the window and is shown once.
	{
		auto waits = GhostTurnedOff();
		CHECK_THAT(waits.came(on, kReads, false, false) == on);
		CHECK_THAT(waits.came(on, kOnline, false, false) == on);
		CHECK_THAT(waits.waiting() == (kReads | kOnline));
		auto taken = waits.take(on, false); // In the background.
		CHECK_THAT(taken.settings == on && !taken.off);
		CHECK_THAT(waits.waiting() == (kReads | kOnline));

		// Also after the application was started anew.
		auto again = GhostTurnedOff(waits.waiting());
		taken = again.take(on, true);
		CHECK_THAT(taken.off == (kReads | kOnline));
		CHECK_THAT(taken.settings.options == (AllOptions() & ~taken.off));
		CHECK_THAT(!again.waiting());
		CHECK_THAT(!again.take(taken.settings, true).off);
	}
	// While catching up, or told once more ("Show").
	{
		auto waits = GhostTurnedOff();
		CHECK_THAT(waits.came(on, kReads, false, true) == on);
		CHECK_THAT(!waits.waiting());
		CHECK_THAT(!waits.take(on, true).off);
		const auto now = waits.came({}, kReads, true, true);
		CHECK_THAT(now.options == kReads);
	}
	// A locked one stays, also if it was locked while the off waited.
	{
		auto locked = on;
		locked.locked = kReads;
		auto waits = GhostTurnedOff();
		CHECK_THAT(waits.came(locked, kReads, false, false) == locked);
		CHECK_THAT(!waits.waiting());
		[[maybe_unused]] const auto now = waits.came(
			on,
			kReads,
			false,
			false);
		const auto taken = waits.take(locked, true);
		CHECK_THAT(taken.settings == locked && !taken.off);
		CHECK_THAT(!waits.waiting());
	}
	// On before the off was shown: nothing has happened.
	{
		auto waits = GhostTurnedOff(kReads);
		CHECK_THAT(waits.came(on, kReads, true, false) == on);
		CHECK_THAT(!waits.waiting());
	}
	// The person has changed it here in between, or nobody sets it.
	{
		auto off = on;
		off.options &= ~Ghost::Options(kReads);
		auto waits = GhostTurnedOff(kReads | kOnline);
		waits.changedHere(on, off);
		CHECK_THAT(waits.waiting() == kOnline);
		waits.unset(kOnline);
		CHECK_THAT(!waits.waiting());
	}
	// It is off here already.
	{
		auto waits = GhostTurnedOff();
		CHECK_THAT(waits.came({}, kReads, false, false)
			== Ghost::Settings());
		CHECK_THAT(!waits.waiting());
	}
	return QString();
}

} // namespace
} // namespace TGHub

int main() {
	return Test::NamedChecks::Run({
		{ "files of older versions", TGHub::OldFiles },
		{ "files of this version", TGHub::NewFiles },
		{ "chats", TGHub::Chats },
		{ "texts", TGHub::Texts },
		{ "copies", TGHub::Copies },
		{ "facts", TGHub::Facts },
		{ "only burned", TGHub::OnlyBurned },
		{ "protected", TGHub::Protected },
		{ "replies", TGHub::Replies },
		{ "link previews", TGHub::Previews },
		{ "versions", TGHub::Versions },
		{ "erasures", TGHub::Erasures },
		{ "other texts", TGHub::OtherTexts },
		{ "lost and brought back", TGHub::LostAndBack },
		{ "not connected any more", TGHub::Leaving },
		{ "a file that is read later", TGHub::Uniting },
		{ "ghost mode is passed on", TGHub::GhostPasses },
		{ "ghost mode comes", TGHub::GhostComes },
	});
}
