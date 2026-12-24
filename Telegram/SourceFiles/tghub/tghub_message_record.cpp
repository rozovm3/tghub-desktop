/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_message_record.h"

namespace TGHub::MessageHistory {
namespace {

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
		result.push_back({ emoji, custom, int(value) });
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

template <typename Type>
void WriteEncoded(QDataStream &stream, const std::optional<Type> &value) {
	stream << (value ? Sync::Encode(*value) : QByteArray());
}

template <typename Type>
[[nodiscard]] std::optional<Type> ReadEncoded(QDataStream &stream) {
	auto bytes = QByteArray();
	stream >> bytes;
	return bytes.isEmpty() ? std::nullopt : Sync::Decode<Type>(bytes);
}

[[nodiscard]] UsageKind ReadKind(quint32 kind) {
	return (kind < kUsageKindCount) ? UsageKind(kind) : UsageKind::File;
}

} // namespace

bool WasDeleted(const Record &record) {
	return record.deleted
		&& (!(record.flags & RecordFlag::Burned)
			|| (record.flags
				& (RecordFlag::BurnedUnsent | RecordFlag::BurnedRemoved)));
}

bool IsShown(const Record &record) {
	return record.deleted
		&& !record.gone
		&& !(record.flags & (RecordFlag::Erased | RecordFlag::OwnCleared));
}

bool IsShown(const Version &version) {
	// This device had no words there, that is only to be known.
	const auto nothing = (version.flags & VersionFlag::VersionOther)
		&& version.text.empty()
		&& version.described.isEmpty();
	return !version.gone
		&& !nothing
		&& !(version.flags & VersionFlag::VersionErased);
}

bool HasShownVersions(const Record &record) {
	return !(record.flags & RecordFlag::Erased)
		&& ranges::any_of(record.versions, [](const Version &version) {
			return IsShown(version);
		});
}

bool IsFromSync(const Stored &stored) {
	return (stored.in == StoredIn::File) && (stored.key.low & kFromSync);
}

int CountErased(const Record &record) {
	constexpr auto kVersion = quint32(VersionFlag::VersionErased)
		| VersionFlag::VersionMediaErased;
	return (record.flags & RecordFlag::Erased)
		? 1
		: (((record.flags & RecordFlag::MediaErased) ? 1 : 0)
			+ int(ranges::count_if(record.versions, [](const Version &e) {
				return (e.flags & kVersion) != 0;
			})));
}

bool LeaveSync(Record &record, bool drop) {
	const auto has = [&](const QByteArray &media, TimeId version) {
		return !media.isEmpty()
			|| ranges::any_of(record.stored, [&](const Stored &entry) {
				return (entry.version == version) && IsFromSync(entry);
			});
	};
	const auto dropFiles = [&](TimeId version) {
		record.stored.erase(
			ranges::remove(record.stored, version, &Stored::version),
			end(record.stored));
	};
	auto &flags = record.flags;
	const auto foreign = (flags & RecordFlag::Foreign) != 0;
	if (drop && (flags & RecordFlag::Erased)) {
		return false;
	}
	if ((drop && (flags & RecordFlag::MediaErased))
		|| (foreign && record.about && !has(record.media, 0))) {
		dropFiles(0);
		record.media = QByteArray();
		flags |= RecordFlag::MediaRemoved;
	}
	if (!has(record.media, 0)) {
		flags &= ~quint32(RecordFlag::FileGone);
	}
	record.file = std::nullopt;
	flags &= ~(quint32(RecordFlag::Erased)
		| RecordFlag::MediaErased
		| RecordFlag::Repeat
		| RecordFlag::FileRepeat);
	if (!foreign || !(flags & RecordFlag::OwnCleared)) {
		flags &= ~(quint32(RecordFlag::Foreign) | RecordFlag::OwnCleared);
	} // Otherwise the message wasn't deleted by others: it stays hidden.

	for (auto i = begin(record.versions); i != end(record.versions);) {
		auto &version = *i;
		const auto replaced = version.replaced;
		if (drop && (version.flags & VersionFlag::VersionErased)) {
			dropFiles(replaced);
			i = record.versions.erase(i);
			if (record.versions.empty() && !record.deleted) {
				return false;
			}
			continue;
		}
		if ((drop && (version.flags & VersionFlag::VersionMediaErased))
			|| ((version.flags & VersionFlag::VersionForeign)
				&& version.about
				&& !has(version.media, replaced))) {
			dropFiles(replaced);
			version.media = QByteArray();
			version.mediaRemoved = true;
		}
		if (!has(version.media, replaced)) {
			version.flags &= ~quint32(VersionFlag::VersionFileGone);
		}
		version.file = std::nullopt;
		version.flags &= ~(quint32(VersionFlag::VersionForeign)
			| VersionFlag::VersionErased
			| VersionFlag::VersionMediaErased
			| VersionFlag::VersionRepeat
			| VersionFlag::VersionFileRepeat);
		++i;
	}
	return true;
}

void Unite(Record &now, Record &&was) {
	if (!now.deleted && was.deleted) {
		std::swap(now, was);
	} else if (now.deleted && was.deleted) {
		now.flags |= was.flags
			& (quint32(RecordFlag::Erased)
				| RecordFlag::MediaErased
				| RecordFlag::MediaHidden
				| RecordFlag::NoForwards
				| RecordFlag::SelfDestruct);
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
		if (!ranges::contains(now.stored, entry)) {
			now.stored.push_back(entry);
		}
	}
}

bool WaitsGone(const Record &record) {
	return (record.gone || (record.flags & RecordFlag::FileGone))
		&& !(record.flags & RecordFlag::Erased);
}

bool WaitsGone(const Record &record, const Version &version) {
	return (version.gone || (version.flags & VersionFlag::VersionFileGone))
		&& !(version.flags & VersionFlag::VersionErased)
		&& !(record.flags & RecordFlag::Erased);
}

int CountGone(const Record &record) {
	return (WaitsGone(record) ? 1 : 0)
		+ int(ranges::count_if(record.versions, [&](const Version &version) {
			return WaitsGone(record, version);
		}));
}

TextWithEntities ShownText(const QString &described, TextWithEntities text) {
	if (described.isEmpty()) {
		return text;
	}
	auto result = TextWithEntities{ described };
	if (!text.text.isEmpty()) {
		result.append(u"\n"_q).append(std::move(text));
	}
	return result;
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
		stream << version.flags << version.described;
		WriteEncoded(stream, version.about);
		WriteEncoded(stream, version.file);
		stream << qint32(version.gone) << version.goneBy;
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
	stream
		<< qint32(record.views)
		<< qint32(record.editDate)
		<< qint32(record.serverDate)
		<< record.described;
	WriteEncoded(stream, record.about);
	WriteEncoded(stream, record.file);
	stream
		<< qint32(record.gone)
		<< quint64(SerializePeerId(record.replyPeer))
		<< record.goneBy;
}

std::optional<Record> ReadRecord(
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
		if (version > 4) {
			stream >> entry.flags >> entry.described;
			entry.about = ReadEncoded<Sync::Media>(stream);
			entry.file = ReadEncoded<Sync::File>(stream);
			auto gone = qint32();
			stream >> gone;
			entry.gone = gone;
		}
		if (version > 6) {
			stream >> entry.goneBy;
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
	if (version > 4) {
		auto serverDate = qint32();
		stream >> serverDate >> result.described;
		result.about = ReadEncoded<Sync::Media>(stream);
		result.file = ReadEncoded<Sync::File>(stream);
		auto gone = qint32();
		stream >> gone;
		if (stream.status() != QDataStream::Ok) {
			return std::nullopt;
		}
		result.serverDate = serverDate;
		result.gone = gone;
	}
	if (version > 5) {
		auto replyPeer = quint64();
		stream >> replyPeer;
		if (stream.status() != QDataStream::Ok) {
			return std::nullopt;
		}
		result.replyPeer = DeserializePeerId(replyPeer);
	} else if (replyTo >= id) {
		// It can't be in this chat, and which one it was isn't known.
		replyTo = 0;
	}
	if (version > 6) {
		stream >> result.goneBy;
		if (stream.status() != QDataStream::Ok) {
			return std::nullopt;
		}
	}
	result.id = id;
	result.date = date;
	result.changed = changed;
	result.deleted = deleted;
	result.from = DeserializePeerId(from);
	result.flags = flags;
	if (version < 5 && deleted) {
		result.flags |= RecordFlag::ForwardsUnknown;
	}
	result.replyTo = replyTo;
	result.topicRootId = topicRootId;
	result.groupedId = groupedId;
	return result;
}

void WriteHidden(QDataStream &stream, const base::flat_set<Hidden> &hidden) {
	stream << quint32(hidden.size());
	for (const auto &entry : hidden) {
		stream
			<< qint64(entry.id.bare)
			<< qint32(entry.date)
			<< qint32(entry.version)
			<< QByteArray(
				reinterpret_cast<const char*>(entry.text.data()),
				entry.text.size());
	}
}

base::flat_set<Hidden> ReadHidden(QDataStream &stream) {
	auto result = base::flat_set<Hidden>();
	auto count = quint32();
	stream >> count;
	for (auto i = quint32(); i != count; ++i) {
		auto id = qint64();
		auto date = qint32();
		auto version = qint32();
		auto text = QByteArray();
		stream >> id >> date >> version >> text;
		auto entry = Hidden{ .id = id, .date = date, .version = version };
		if (stream.status() != QDataStream::Ok
			|| text.size() != int(entry.text.size())) {
			stream.setStatus(QDataStream::ReadCorruptData);
			break;
		}
		memcpy(entry.text.data(), text.constData(), entry.text.size());
		result.emplace(entry);
	}
	return result;
}

} // namespace TGHub::MessageHistory
