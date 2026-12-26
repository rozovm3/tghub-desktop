/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_message_history_state.h"

#include "base/unixtime.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "tghub/tghub_sync_translate.h"
#include "ui/image/image_location_factory.h"
#include "ui/image/image_prepare.h"

// What TGHub Sync brings to the archive of tghub_message_history.h and what
// it takes from there: docs/spec/sync-clients.md of the TGHub repository.
// Nothing here sends anything to Telegram.
namespace TGHub::MessageHistory {
namespace {

constexpr auto kSkew = TimeId(24 * 60 * 60);
constexpr auto kLastDate = uint32(0x7FFFFFFE);
constexpr auto kMaxPhotoSize = int64(100) * 1024 * 1024;
constexpr auto kMaxPhotoSide = 5120;
constexpr auto kSentDatesLimit = 1000;
constexpr auto kShortReads = 3;

// Of a file to be uploaded.
constexpr auto kUploadLimit = int64(100) * 1024 * 1024;
constexpr auto kUploadLimitLarge = int64(1024) * 1024 * 1024;

[[nodiscard]] DocumentId MediaIdFor(const Sync::Id &blob) {
	auto result = uint64();
	memcpy(&result, blob.data(), sizeof(result));
	return result | kFromSync;
}

[[nodiscard]] std::optional<QString> NotEmpty(const QString &text) {
	return text.isEmpty() ? std::nullopt : std::make_optional(text);
}

[[nodiscard]] std::optional<uint32> Positive(int value) {
	return (value > 0) ? std::make_optional(uint32(value)) : std::nullopt;
}

[[nodiscard]] Sync::MediaKind SyncKindOf(not_null<DocumentData*> document) {
	using Kind = Sync::MediaKind;
	return document->sticker()
		? Kind::Sticker
		: document->isVideoMessage()
		? Kind::Round
		: document->isVoiceMessage()
		? Kind::Voice
		: document->isAnimation()
		? Kind::Gif
		: document->isVideoFile()
		? Kind::Video
		: document->isAudioFile()
		? Kind::Music
		: Kind::File;
}

[[nodiscard]] QVector<MTPDocumentAttribute> AttributesFor(
		const Sync::Media &about) {
	using Kind = Sync::MediaKind;
	const auto kind = about.kind;
	const auto seconds = about.durationMs.value_or(0) / 1000.;
	const auto side = [](std::optional<uint32> value) {
		return MTP_int(int(std::min(value.value_or(0), uint32(16384))));
	};
	auto result = QVector<MTPDocumentAttribute>();
	if (kind == Kind::Video || kind == Kind::Round || kind == Kind::Gif) {
		using Flag = MTPDdocumentAttributeVideo::Flag;
		result.push_back(MTP_documentAttributeVideo(
			MTP_flags(Flag::f_supports_streaming
				| (kind == Kind::Round ? Flag::f_round_message : Flag())),
			MTP_double(seconds),
			side(about.width),
			side(about.height),
			MTPint(), // preload_prefix_size
			MTPdouble(), // video_start_ts
			MTPstring())); // video_codec
	}
	if (kind == Kind::Gif) {
		result.push_back(MTP_documentAttributeAnimated());
	}
	if (kind == Kind::Voice || kind == Kind::Music) {
		using Flag = MTPDdocumentAttributeAudio::Flag;
		const auto title = about.title.value_or(QString());
		const auto performer = about.performer.value_or(QString());
		const auto waveform = about.waveform.value_or(QByteArray());
		result.push_back(MTP_documentAttributeAudio(
			MTP_flags((kind == Kind::Voice ? Flag::f_voice : Flag())
				| (title.isEmpty() ? Flag() : Flag::f_title)
				| (performer.isEmpty() ? Flag() : Flag::f_performer)
				| (waveform.isEmpty() ? Flag() : Flag::f_waveform)),
			MTP_int(int(std::min(seconds, 1e8))),
			MTP_string(title),
			MTP_string(performer),
			MTP_bytes(waveform)));
	}
	if (const auto name = about.name.value_or(QString()); !name.isEmpty()) {
		result.push_back(MTP_documentAttributeFilename(MTP_string(name)));
	}
	return result;
}

// Without kinds: of all kinds.
} // namespace

std::optional<Sync::Media> AboutMedia(const ReadMedia &media, bool spoiler) {
	if (const auto photo = media.photo) {
		return Sync::Media{
			.kind = Sync::MediaKind::Photo,
			.size = uint64(std::max(
				photo->imageByteSize(Data::PhotoSize::Large),
				0)),
			.width = Positive(photo->width()),
			.height = Positive(photo->height()),
			.spoiler = spoiler,
			.preview = (photo->inlineThumbnailBytes().isEmpty()
				? std::nullopt
				: std::make_optional(photo->inlineThumbnailBytes())),
		};
	}
	const auto document = media.document;
	if (!document) {
		return std::nullopt;
	}
	const auto song = document->song();
	const auto voice = document->voice();
	// Of a damaged waveform there is only a mark.
	const auto waveform = (voice
		&& !voice->waveform.isEmpty()
		&& voice->waveform[0] >= 0)
		? documentWaveformEncode5bit(voice->waveform)
		: QByteArray();
	return Sync::Media{
		.kind = SyncKindOf(document),
		.size = uint64(std::max(document->size, int64())),
		.name = NotEmpty(document->filename()),
		.mime = NotEmpty(document->mimeString()),
		.width = Positive(document->dimensions.width()),
		.height = Positive(document->dimensions.height()),
		.durationMs = (document->hasDuration()
			? std::make_optional(uint64(std::max(
				document->duration(),
				crl::time())))
			: std::nullopt),
		.title = song ? NotEmpty(song->title) : std::nullopt,
		.performer = song ? NotEmpty(song->performer) : std::nullopt,
		.spoiler = spoiler,
		.preview = (document->inlineThumbnailBytes().isEmpty()
			? std::nullopt
			: std::make_optional(document->inlineThumbnailBytes())),
		.waveform = (waveform.isEmpty()
			? std::nullopt
			: std::make_optional(waveform)),
	};
}

std::optional<Sync::Media> AboutMedia(Data::Media *media) {
	// The picture or the file of a link preview isn't the message's own.
	return (media && !media->webpage())
		? AboutMedia(
			ReadMedia{ media->photo(), media->document() },
			media->hasSpoiler())
		: std::nullopt;
}

void State::setSync(SyncPort *port) {
	_sync = port;
	if (!port) {
		_touched.clear();
		_afterSave.clear();
	}
}

bool State::synced() const {
	return (_sync != nullptr);
}

void State::sentWithDate(not_null<const HistoryItem*> item, TimeId date) {
	const auto id = item->fullId();
	const auto was = _sentDates.find(id);
	if (item->date() == date || date <= 0) {
		if (was != end(_sentDates)) {
			_sentDates.erase(was);
		}
		return;
	} else if (_sentDates.size() >= kSentDatesLimit) {
		_sentDates.erase(ranges::min_element(
			_sentDates,
			ranges::less(),
			[](const auto &pair) { return pair.second; }));
	}
	_sentDates[id] = date;
}

TimeId State::serverDate(not_null<const HistoryItem*> item) const {
	const auto i = _sentDates.find(item->fullId());
	return (i != end(_sentDates)) ? i->second : item->date();
}

bool State::fromSync(not_null<const DocumentData*> document) const {
	return _syncDocuments.contains(document->id);
}

bool State::travels(PeerId peer) const {
	return _sync && Sync::Travels(peer, _session->userId());
}

// What another device saw deleted may still be there for this one.
bool State::showsNow(PeerId peer, const Record &record) const {
	return IsShown(record)
		&& (!(record.flags & RecordFlag::Foreign)
			|| !_session->data().message(peer, record.id));
}

void State::touch(PeerId peer, MsgId id) {
	changed(peer);
	_touched.emplace(peer, id);
}

auto State::TargetOf(
		PeerId peer,
		const Record &record,
		const Version *version)
-> std::optional<Sync::Target> {
	if (version) {
		if (const auto key = Sync::KeyFrom(peer, record, *version)) {
			return Sync::TargetVersion{ *key };
		}
	} else if (const auto key = Sync::KeyFrom(peer, record)) {
		return Sync::TargetCopy{ *key };
	}
	return std::nullopt;
}

// None if it can't be read now: what has come must come once more.
Chat *State::syncChat(PeerId peer) {
	auto &result = chat(peer);
	if (result.unread) {
		_syncUnread = true;
		return nullptr;
	}
	return &result;
}

State::Found State::find(const Sync::MsgKey &key) {
	const auto peer = Sync::PeerTo(key.peer);
	if (!peer || !travels(peer)) {
		return {};
	} else if (!_indexUnread && !_chats.contains(peer)) {
		return {};
	}
	const auto known = syncChat(peer);
	if (!known) {
		return {};
	}
	auto &chat = *known;
	const auto j = chat.records.find(MsgId(key.id));
	if (j == end(chat.records)
		|| uint32(j->second.givenDate()) != key.date) {
		return { &chat, peer };
	}
	return { &chat, peer, &j->second };
}

State::Found State::find(const Sync::Target &target) {
	auto result = find(Sync::MessageOf(target));
	const auto wanted = std::get_if<Sync::TargetVersion>(&target);
	if (!wanted || !result.record) {
		return result;
	}
	for (auto &version : result.record->versions) {
		const auto key = Sync::KeyFrom(result.peer, *result.record, version);
		if (key == wanted->value) {
			result.version = &version;
			return result;
		}
	}
	result.record = nullptr;
	return result;
}

// -------------------------------------------------------------- to the engine

// Records of older versions of the archive have only the media itself.
void State::fillAbout(Record &record) {
	if (!record.about
		&& !record.media.isEmpty()
		&& !(record.flags & RecordFlag::OfPreview)) {
		record.about = AboutMedia(
			DeserializeMedia(_session, record.media),
			false);
	}
	for (auto &version : record.versions) {
		if (!version.about
			&& !version.media.isEmpty()
			&& !(version.flags & VersionFlag::VersionOfPreview)) {
			version.about = AboutMedia(
				DeserializeMedia(_session, version.media),
				false);
		}
	}
}

// Records of older versions don't tell whether it was allowed.
void State::fillForwards(PeerId peer, Record &record) {
	const auto loaded = (record.flags & RecordFlag::ForwardsUnknown)
		? _session->data().peerLoaded(peer)
		: nullptr;
	if (!loaded) {
		return;
	}
	record.flags &= ~quint32(RecordFlag::ForwardsUnknown);
	if (!loaded->allowsForwarding()) {
		record.flags |= RecordFlag::NoForwards;
	}
	changed(peer);
}

void State::passCopy(PeerId peer, MsgId id) {
	if (!travels(peer)) {
		return;
	}
	auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records)
		|| !i->second.deleted
		|| i->second.gone
		|| (i->second.flags & RecordFlag::Foreign)) {
		return;
	}
	fillForwards(peer, i->second);
	auto copy = Sync::CopyFrom(peer, i->second);
	if (!copy) {
		return;
	}
	const auto repeat = (i->second.flags & RecordFlag::Repeat) != 0;
	const auto taken = crl::guard(this, [=] {
		auto &records = chat(peer).records;
		const auto i = records.find(id);
		if (i != end(records)) {
			i->second.flags &= ~quint32(RecordFlag::Repeat);
			changed(peer);
		}
	});
	_sync->record(
		Sync::BodyCopy{ std::move(*copy) },
		repeat ? Fn<void()>(taken) : nullptr);
}

void State::passVersion(PeerId peer, MsgId id, TimeId replaced) {
	if (!travels(peer)) {
		return;
	}
	const auto find = [=](State *state) -> Version* {
		auto &records = state->chat(peer).records;
		const auto i = records.find(id);
		if (i == end(records)) {
			return nullptr;
		}
		auto &versions = i->second.versions;
		const auto j = ranges::find(versions, replaced, &Version::replaced);
		return (j != end(versions)) ? &*j : nullptr;
	};
	const auto found = find(this);
	if (!found
		|| found->gone
		|| (found->flags
			& (VersionFlag::VersionForeign | VersionFlag::VersionOther))) {
		return;
	}
	auto version = Sync::VersionFrom(
		peer,
		chat(peer).records.find(id)->second,
		*found);
	if (!version) {
		return;
	}
	const auto repeat = (found->flags & VersionFlag::VersionRepeat) != 0;
	const auto taken = crl::guard(this, [=] {
		if (const auto version = find(this)) {
			version->flags &= ~quint32(VersionFlag::VersionRepeat);
			changed(peer);
		}
	});
	_sync->record(
		Sync::BodyVersion{ std::move(*version) },
		repeat ? Fn<void()>(taken) : nullptr);
}

void State::passFile(PeerId peer, MsgId id, TimeId version) {
	if (!travels(peer)) {
		return;
	}
	const auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records)) {
		return;
	}
	const auto &record = i->second;
	const auto j = ranges::find(
		record.versions,
		version,
		&Version::replaced);
	if (version && j == end(record.versions)) {
		return;
	}
	const auto target = TargetOf(peer, record, version ? &*j : nullptr);
	if (!target) {
		return;
	}
	// The engine may know the file under a name that doesn't count any more.
	const auto &file = version ? j->file : record.file;
	const auto marked = version
		? (j->flags & VersionFlag::VersionFileRepeat)
		: (record.flags & RecordFlag::FileRepeat);
	const auto again = marked && file;
	const auto here = (syncFileSize(*target, again) > 0);
	if ((here && _sync->upload(*target, again)) || !marked) {
		return;
	} else if (file) {
		_sync->record(Sync::BodyFile{ *file }, crl::guard(this, [=] {
			syncFilePassed(*target);
		}));
	} else if (!here) {
		syncFilePassed(*target);
	}
}

void State::syncFilePassed(const Sync::Target &target) {
	const auto found = find(target);
	if (!found.record) {
		return;
	}
	auto &flags = found.version ? found.version->flags : found.record->flags;
	const auto mark = found.version
		? quint32(VersionFlag::VersionFileRepeat)
		: quint32(RecordFlag::FileRepeat);
	if (flags & mark) {
		flags &= ~mark;
		changed(found.peer);
	}
}

void State::passErased(
		PeerId peer,
		std::vector<Sync::MsgId> ids,
		bool all) {
	const auto name = Sync::PeerFrom(peer);
	if (!name || !travels(peer) || (ids.empty() && !all)) {
		return;
	}
	const auto until = all
		? std::make_optional(uint32(base::unixtime::now()))
		: std::nullopt;
	for (auto &part : Sync::Erasing(*name, std::move(ids), until)) {
		_sync->record(Sync::BodyEraseMessages{ std::move(part) });
	}
}

// Other devices of mine would take it for deleted by others.
void State::passCleared(not_null<History*> history) {
	const auto peer = history->peer->id;
	const auto key = Sync::PeerFrom(peer);
	if (!key || !travels(peer)) {
		return;
	}
	const auto now = base::unixtime::now();
	const auto last = history->lastMessage();
	const auto known = last && last->isRegular();
	_sync->record(Sync::BodyOwnClear{ {
		.peer = *key,
		.last = {
			uint32(known ? serverDate(last) : now),
			known ? uint32(last->id.bare) : uint32(0xFFFFFFFF),
		},
		.at = uint32(now),
	} });
}

// So that it doesn't come back from the other devices.
void State::hideHere(PeerId peer, const Record &record) {
	if (!travels(peer)) {
		return;
	}
	auto &hidden = chat(peer).hidden;
	const auto date = record.givenDate();
	if (record.deleted) {
		hidden.emplace(Hidden{ .id = record.id, .date = date });
	} else {
		for (const auto &version : record.versions) {
			if (const auto key = Sync::KeyFrom(peer, record, version)) {
				hidden.emplace(Hidden{
					.id = record.id,
					.date = date,
					.version = TimeId(key->date),
					.text = key->text,
				});
			}
		}
	}
	changed(peer);
}

std::vector<PeerId> State::syncChats(TimeId since) const {
	auto result = std::vector<PeerId>();
	for (const auto &[peer, chat] : _chats) {
		// Not known of what an older version has written.
		if (travels(peer)
			&& (chat.loaded
				|| !chat.changed
				|| chat.changed >= since - kSkew)) {
			result.push_back(peer);
		}
	}
	return result;
}

auto State::syncOwn(PeerId peer, TimeId since) -> std::vector<Own> {
	auto entries = std::vector<Own>();
	for (auto &[id, record] : chat(peer).records) {
		const auto repeat = (record.flags & RecordFlag::Repeat);
		const auto own = !(record.flags & RecordFlag::Foreign)
			&& (repeat || record.changed >= since - kSkew);
		if (record.deleted
			&& !record.gone
			&& (own || (record.flags & RecordFlag::FileRepeat))) {
			entries.push_back({ id });
		}
		for (const auto &version : record.versions) {
			constexpr auto kNotOwn = quint32(VersionFlag::VersionForeign)
				| VersionFlag::VersionOther;
			const auto own = !(version.flags & kNotOwn)
				&& ((version.flags & VersionFlag::VersionRepeat)
					|| version.replaced >= since - kSkew);
			if (!version.gone
				&& (own
					|| (version.flags & VersionFlag::VersionFileRepeat))) {
				entries.push_back({ id, version.replaced });
			}
		}
		if (!entries.empty() && entries.back().id == id) {
			fillAbout(record);
		}
	}
	return entries;
}

void State::syncPass(PeerId peer, Own own) {
	if (own.version) {
		passVersion(peer, own.id, own.version);
	} else {
		passCopy(peer, own.id);
	}
	passFile(peer, own.id, own.version);
}

bool State::syncForget(bool drop) {
	_allLeave = _indexUnread;
	auto peers = std::vector<PeerId>();
	for (const auto &[peer, chat] : _chats) {
		peers.push_back(peer);
	}
	for (const auto peer : peers) {
		auto &chat = this->chat(peer);
		if (chat.unread) {
			chat.leaves = true; // When it can be read.
			_indexDirty = true;
		} else {
			leaveSync(peer, chat, drop);
		}
	}
	return syncApplied();
}

void State::leaveSync(PeerId peer, Chat &chat, bool drop) {
	if (base::take(chat.leaves)) {
		_indexDirty = true;
	}
	auto forgotten = std::vector<MsgId>();
	for (auto &[id, record] : chat.records) {
		const auto was = record;
		if (!LeaveSync(record, drop)) {
			record = was;
			forgotten.push_back(id);
		} else if (record != was) {
			auto left = was.stored;
			left.erase(ranges::remove_if(left, [&](const Stored &entry) {
				return ranges::contains(record.stored, entry);
			}), end(left));
			release(left);
			touch(peer, id);
		}
	}
	for (const auto id : forgotten) {
		forget(peer, id);
	}
}

void State::setIndexFlags(quint32 flags) {
	if (_indexFlags != flags) {
		_indexFlags = flags;
		_indexDirty = true;
		[[maybe_unused]] const auto saved = save(true);
	}
}

void State::syncEnded() {
	if (_indexFlags & SyncEnded) {
		return; // The same is told at every start.
	}
	// On the disk before anything else, this has to hold.
	setIndexFlags(_indexFlags | CleanupPaused);
	if (syncForget(false)) {
		setIndexFlags(_indexFlags | SyncEnded);
	}
}

void State::syncBegan() {
	setIndexFlags(_indexFlags & ~quint32(SyncEnded));
}

void State::pauseCleanup() {
	setIndexFlags(_indexFlags | CleanupPaused);
}

void State::confirmTerms() {
	setIndexFlags(_indexFlags & ~quint32(CleanupPaused));
}

bool State::cleanupPaused() const {
	return (_indexFlags & CleanupPaused) != 0;
}

int State::syncCountErased() {
	auto result = 0;
	for (auto &[peer, chat] : _chats) {
		if (!chat.loaded) {
			load(peer, chat);
		}
		for (const auto &[id, record] : chat.records) {
			result += CountErased(record);
		}
	}
	return result;
}

// ------------------------------------------------------------ from the engine

void State::syncMerged(const Sync::Body &body) {
	v::match(body, [&](const Sync::BodyCopy &copy) {
		copyCame(copy.value);
	}, [&](const Sync::BodyVersion &version) {
		versionCame(version.value);
	}, [&](const Sync::BodyFile &file) {
		fileCame(file.value);
	}, [&](const Sync::BodyEvict &evict) {
		filesWent(evict.value.blobs);
	}, [&](const auto &) {
		erase(body, Erasing::Delete);
	});
}

void State::syncErased(const Sync::Body &body) {
	erase(body, Erasing::Hide);
}

void State::syncReturned(const Sync::Body &body) {
	erase(body, Erasing::Return);
}

void State::copyCame(const Sync::Copy &copy) {
	const auto peer = Sync::PeerTo(copy.key.peer);
	const auto id = MsgId(copy.key.id);
	const auto date = TimeId(copy.key.date);
	const auto facts = copy.flags;
	if (!peer
		|| copy.captured > kLastDate
		|| !travels(peer)
		|| !IsServerMsgId(id)
		|| date <= 0
		|| !Sync::IsCopy(facts)) {
		return;
	}
	const auto data = _session->data().peer(peer);
	noteKind(data);
	const auto readable = syncChat(peer);
	if (!readable) {
		return;
	}
	auto &chat = *readable;
	const auto i = chat.records.find(id);
	const auto known = (i != end(chat.records));
	if (chat.hidden.contains(Hidden{ .id = id, .date = date })) {
		return;
	} else if (known && i->second.givenDate() != date) {
		return; // Not a message that Telegram has here.
	} else if (!known || !i->second.deleted) {
		const auto kind = kindOf(peer, chat);
		const auto accepted = (facts & Sync::kFactKeptByMe)
			? Saving::KeepsForMe(data, kind)
			: Saving::SavesDeleted(data, kind);
		const auto days = kind ? settings().retention(*kind) : 0;
		const auto till = base::unixtime::now() - TimeId(days) * 86400;
		if (!accepted || (days && TimeId(copy.captured) < till)) {
			return;
		}
	}
	auto &record = known ? i->second : chat.records[id];
	if (!record.deleted) {
		const auto erased = record.flags & RecordFlag::Erased;
		record.flags = RecordFlag::Foreign | erased;
	}
	const auto changed = record.changed;
	Sync::KeepOtherText(record, copy, base::unixtime::now());
	Sync::Apply(record, copy, _session->userId());
	record.changed = std::max(record.changed, changed);
	touch(peer, id);
}

void State::versionCame(const Sync::Version &version) {
	const auto peer = Sync::PeerTo(version.message.peer);
	const auto id = MsgId(version.message.id);
	const auto date = TimeId(version.message.date);
	const auto key = Sync::KeyFrom(version);
	if (!peer
		|| !travels(peer)
		|| !IsServerMsgId(id)
		|| date <= 0
		|| !key.date
		|| key.date > kLastDate
		|| version.captured > kLastDate) {
		return;
	}
	const auto data = _session->data().peer(peer);
	noteKind(data);
	const auto readable = syncChat(peer);
	if (!readable) {
		return;
	}
	auto &chat = *readable;
	const auto i = chat.records.find(id);
	const auto known = (i != end(chat.records));
	if (chat.hidden.contains(Hidden{ .id = id, .date = date })
		|| chat.hidden.contains(Hidden{
			.id = id,
			.date = date,
			.version = TimeId(key.date),
			.text = key.text,
		})
		|| (known && i->second.givenDate() != date)) {
		return;
	}
	auto came = Sync::VersionTo(version, _session->userId());
	const auto was = find(Sync::Target(Sync::TargetVersion{ key }));
	if (const auto own = was.version) {
		// It has the same words. Only the formatting may be poorer here.
		if (own->flags & VersionFlag::VersionForeign) {
			own->text = came.text;
			own->about = came.about;
			own->kind = came.kind;
		} else if (own->flags & VersionFlag::VersionOther) {
			own->flags |= VersionFlag::VersionForeign;
		}
		own->flags &= ~quint32(VersionFlag::VersionOther);
		own->gone = 0;
		if (!(own->flags & VersionFlag::VersionFileGone)) {
			own->goneBy.clear();
		}
		touch(peer, id);
		return;
	}
	const auto kind = kindOf(peer, chat);
	const auto days = kind ? settings().retention(*kind) : 0;
	const auto till = base::unixtime::now() - TimeId(days) * 86400;
	if (!Saving::SavesEdits(data, kind)
		|| (days && came.replaced < till)) {
		return;
	}
	auto &record = known ? i->second : chat.records[id];
	if (!known) {
		record.id = id;
		record.date = date;
		record.flags = RecordFlag::Foreign;
		record.topicRootId = MsgId(1);
	}
	auto &versions = record.versions;
	while (ranges::contains(versions, came.replaced, &Version::replaced)) {
		++came.replaced;
	}
	record.changed = std::max(record.changed, came.replaced);
	const auto where = ranges::upper_bound(
		versions,
		came.replaced,
		ranges::less(),
		&Version::replaced);
	versions.insert(where, std::move(came));
	touch(peer, id);
}

void State::fileCame(const Sync::File &file) {
	const auto found = find(file.target);
	if (!found.record) {
		return;
	}
	const auto version = found.version;
	auto &was = version ? version->file : found.record->file;
	auto &flags = version ? version->flags : found.record->flags;
	const auto marks = version
		? (quint32(VersionFlag::VersionFileGone)
			| VersionFlag::VersionFileRepeat)
		: (quint32(RecordFlag::FileGone) | RecordFlag::FileRepeat);
	const auto marked = (flags & marks) != 0;
	flags &= ~marks;
	if (was == file) {
		if (marked) {
			touch(found.peer, found.record->id);
		}
		return;
	}
	was = file;
	touch(found.peer, found.record->id);

	if (downloadsItself(found)) {
		_sync->download(file);
	}
}

bool State::downloadsItself(const Found &found) {
	const auto &about = found.record->about;
	const auto kind = about ? about->kind : Sync::MediaKind::File;
	const auto itself = (kind == Sync::MediaKind::Photo)
		|| (kind == Sync::MediaKind::Voice);
	return itself
		&& _sync->downloadsItself()
		&& syncFileParts(found).empty()
		&& !found.version
		&& IsShown(*found.record)
		&& !(found.record->flags & RecordFlag::MediaHidden)
		&& Saving::SavesMedia(_session->data().peer(found.peer));
}

// The engine downloads what was asked for last before the rest, so what
// waits in the chat that opens is asked for again, the newest at the end.
void State::downloadFirst(PeerId peer) {
	if (!_sync || _downloadsFirst == peer) {
		return;
	}
	_downloadsFirst = peer;
	auto &chat = this->chat(peer);
	for (auto &[id, record] : chat.records) {
		const auto found = Found{ &chat, peer, &record };
		if (record.file
			&& !(record.flags & RecordFlag::MediaRemoved)
			&& downloadsItself(found)) {
			_sync->download(*record.file);
		}
	}
}

void State::filesWent(const std::vector<Sync::Id> &blobs) {
	const auto went = [&](std::optional<Sync::File> &file) {
		if (!file || !ranges::contains(blobs, file->blob)) {
			return false;
		}
		file = std::nullopt;
		return true;
	};
	auto peers = std::vector<PeerId>();
	for (const auto &[peer, chat] : _chats) {
		peers.push_back(peer);
	}
	_syncUnread = _syncUnread || _indexUnread;
	for (const auto peer : peers) {
		const auto chat = syncChat(peer);
		if (!chat) {
			continue;
		}
		for (auto &[id, record] : chat->records) {
			auto any = went(record.file);
			for (auto &version : record.versions) {
				any = went(version.file) || any;
			}
			if (any) {
				touch(peer, id);
			}
		}
	}
}

void State::erase(const Sync::Body &body, Erasing how) {
	const auto each = [&](
			const Sync::Peer &peer,
			const std::vector<Sync::MsgId> &ids,
			auto &&callback) {
		for (const auto &id : ids) {
			const auto found = find(Sync::MsgKey{ peer, id.date, id.id });
			if (how == Erasing::Delete && found.chat) {
				// It won't come any more, nothing to keep away.
				found.chat->hidden.remove(Hidden{
					.id = MsgId(id.id),
					.date = TimeId(id.date),
				});
			}
			if (found.record) {
				callback(found);
			}
		}
	};
	v::match(body, [&](const Sync::BodyEraseMessages &erased) {
		each(erased.value.peer, erased.value.ids, [&](const Found &found) {
			eraseCopy(found.peer, *found.record, how);
		});
	}, [&](const Sync::BodyEraseVersions &erased) {
		for (const auto &key : erased.value.keys) {
			const auto found = find(Sync::Target(Sync::TargetVersion{ key }));
			if (!found.version) {
				continue;
			}
			const auto id = found.record->id;
			auto &flags = found.version->flags;
			if (how == Erasing::Delete) {
				eraseVersion(found.peer, id, found.version->replaced);
			} else if (how == Erasing::Hide) {
				flags |= VersionFlag::VersionErased;
			} else {
				flags &= ~quint32(VersionFlag::VersionErased);
				if (!(flags & VersionFlag::VersionForeign)) {
					flags |= VersionFlag::VersionRepeat
						| VersionFlag::VersionFileRepeat;
					found.version->file = std::nullopt;
				}
			}
			touch(found.peer, id);
		}
	}, [&](const Sync::BodyEraseMedia &erased) {
		// The kinds are only for a term: of these messages all is meant.
		each(erased.value.peer, erased.value.ids, [&](const Found &found) {
			auto &record = *found.record;
			const auto apply = [&](
					quint32 &flags,
					std::optional<Sync::File> &file,
					quint32 flag,
					quint32 foreign,
					quint32 repeat) {
				if (how == Erasing::Return) {
					flags &= ~flag;
					if (!(flags & foreign)) {
						flags |= repeat;
						file = std::nullopt;
					}
				} else {
					flags |= flag;
				}
			};
			const auto remove = [&](TimeId version) {
				dropStoredIf(record, [&](const Stored &entry) {
					return (entry.version == version);
				});
			};
			if (record.about || !record.media.isEmpty()) {
				apply(
					record.flags,
					record.file,
					RecordFlag::MediaErased,
					RecordFlag::Foreign,
					RecordFlag::Repeat | RecordFlag::FileRepeat);
				if (how == Erasing::Delete) {
					remove(0);
					record.media = QByteArray();
					record.file = std::nullopt;
					record.flags &= ~(quint32(RecordFlag::MediaErased)
						| RecordFlag::FileGone
						| RecordFlag::FileRepeat);
					record.flags |= RecordFlag::MediaRemoved;
				}
			}
			for (auto &version : record.versions) {
				if (!version.about && version.media.isEmpty()) {
					continue;
				}
				apply(
					version.flags,
					version.file,
					VersionFlag::VersionMediaErased,
					VersionFlag::VersionForeign,
					(VersionFlag::VersionRepeat
						| VersionFlag::VersionFileRepeat));
				if (how == Erasing::Delete) {
					remove(version.replaced);
					version.media = QByteArray();
					version.file = std::nullopt;
					version.flags &= ~(quint32(
						VersionFlag::VersionMediaErased)
						| VersionFlag::VersionFileGone
						| VersionFlag::VersionFileRepeat);
					version.mediaRemoved = true;
				}
			}
			touch(found.peer, record.id);
		});
	}, [](const auto &) {
	});
}

void State::eraseCopy(PeerId peer, Record &record, Erasing how) {
	const auto id = record.id;
	if (how == Erasing::Delete) {
		_touched.remove(std::make_pair(peer, id));
		forget(peer, id);
		return;
	} else if (how == Erasing::Hide) {
		record.flags |= RecordFlag::Erased;
	} else {
		record.flags &= ~quint32(RecordFlag::Erased);
		// The server had deleted the files at once.
		if (record.deleted && !(record.flags & RecordFlag::Foreign)) {
			record.flags |= RecordFlag::Repeat | RecordFlag::FileRepeat;
			record.file = std::nullopt;
		}
		for (auto &version : record.versions) {
			constexpr auto kNotOwn = quint32(VersionFlag::VersionForeign)
				| VersionFlag::VersionOther;
			if (!(version.flags & kNotOwn)) {
				version.flags |= VersionFlag::VersionRepeat
					| VersionFlag::VersionFileRepeat;
				version.file = std::nullopt;
			}
		}
	}
	touch(peer, id);
}

void State::syncHidden(const Sync::MsgKey &key) {
	const auto found = find(key);
	if (found.record && found.record->deleted) {
		found.record->flags |= RecordFlag::OwnCleared;
		touch(found.peer, found.record->id);
	}
}

// The versions of the message stay.
void State::dropCopyPart(PeerId peer, Record &record) {
	const auto id = record.id;
	if (record.versions.empty()) {
		_touched.remove(std::make_pair(peer, id));
		forget(peer, id);
		return;
	}
	dropStoredIf(record, [](const Stored &entry) {
		return !entry.version;
	});
	auto left = Record{
		.id = id,
		.date = record.date,
		.changed = record.changed,
		.from = record.from,
		.flags = record.flags & (RecordFlag::Out | RecordFlag::Post),
		.topicRootId = record.topicRootId,
		.versions = std::move(record.versions),
		.stored = std::move(record.stored),
		.serverDate = record.serverDate,
	};
	left.flags |= RecordFlag::Foreign;
	record = std::move(left);
	touch(peer, id);
}

void State::syncGone(const Sync::Lost &what, const QStringList &by) {
	const auto now = base::unixtime::now();
	if (const auto message = std::get_if<Sync::LostMessage>(&what)) {
		const auto found = find(message->value);
		if (!found.record) {
			return;
		} else if (const auto version = found.version) {
			if (version->flags & VersionFlag::VersionForeign) {
				version->gone = now;
				version->goneBy = by;
			} else {
				version->flags |= VersionFlag::VersionRepeat
					| VersionFlag::VersionFileRepeat;
				version->file = std::nullopt;
			}
		} else if (found.record->deleted) {
			Sync::LoseCopy(*found.record, now, by);
		} else {
			return;
		}
		goneTouched(found);
	} else if (const auto file = std::get_if<Sync::LostFile>(&what)) {
		const auto found = find(file->value);
		if (!found.record) {
			return;
		}
		const auto version = found.version;
		const auto parts = syncFileParts(found);
		auto &was = version ? version->file : found.record->file;
		auto &flags = version ? version->flags : found.record->flags;
		if (!parts.empty() && !IsFromSync(parts.front())) {
			flags |= version
				? quint32(VersionFlag::VersionFileRepeat)
				: quint32(RecordFlag::FileRepeat);
			was = std::nullopt;
		} else if (was || !parts.empty()) {
			flags |= version
				? quint32(VersionFlag::VersionFileGone)
				: quint32(RecordFlag::FileGone);
			(version ? version->goneBy : found.record->goneBy) = by;
		} else {
			return;
		}
		goneTouched(found);
	}
}

// The server keeps the file of what is hidden for a week, so it is fetched
// before the person has decided.
void State::goneTouched(const Found &found) {
	if (CountGone(*found.record)) {
		found.chat->gone = true;
	}
	touch(found.peer, found.record->id);

	const auto version = found.version;
	const auto waits = version
		? WaitsGone(*found.record, *version)
		: WaitsGone(*found.record);
	const auto &file = version ? version->file : found.record->file;
	if (waits
		&& file
		&& _sync->downloadsItself()
		&& Saving::SavesMedia(_session->data().peer(found.peer))
		&& syncFileParts(found).empty()) {
		_sync->download(*file);
	}
}

std::vector<PeerId> State::chatsWithGone() const {
	auto result = std::vector<PeerId>();
	for (const auto &[peer, chat] : _chats) {
		if (chat.gone) {
			result.push_back(peer);
		}
	}
	return result;
}

std::vector<State::Gone> State::syncListGone() {
	auto result = std::vector<Gone>();
	for (const auto peer : chatsWithGone()) {
		for (const auto &[id, record] : chat(peer).records) {
			if (WaitsGone(record)) {
				result.push_back({
					.peer = peer,
					.date = record.givenDate(),
					.text = ShownText(record.described, record.text).text,
					.by = record.goneBy,
				});
			}
			for (const auto &version : record.versions) {
				if (WaitsGone(record, version)) {
					result.push_back({
						.peer = peer,
						.date = version.date,
						.text = ShownText(
							version.described,
							version.text).text,
						.by = version.goneBy,
					});
				}
			}
		}
	}
	return result;
}

void State::syncDropGone() {
	for (const auto peer : chatsWithGone()) {
		auto versions = std::vector<std::pair<MsgId, TimeId>>();
		auto copies = std::vector<MsgId>();
		const auto dropFile = [&](
				Record &record,
				TimeId version,
				std::optional<Sync::File> &file) {
			file = std::nullopt;
			dropStoredIf(record, [&](const Stored &entry) {
				return (entry.version == version) && IsFromSync(entry);
			});
		};
		for (auto &[id, record] : chat(peer).records) {
			if (!CountGone(record)) {
				continue;
			}
			touch(peer, id);
			for (auto &version : record.versions) {
				if (!WaitsGone(record, version)) {
					continue;
				} else if (version.gone) {
					versions.emplace_back(id, version.replaced);
					continue;
				}
				version.flags &= ~quint32(VersionFlag::VersionFileGone);
				version.goneBy.clear();
				dropFile(record, version.replaced, version.file);
			}
			if (!WaitsGone(record)) {
				continue;
			} else if (record.gone) {
				copies.push_back(id);
				continue;
			}
			record.flags &= ~quint32(RecordFlag::FileGone);
			record.goneBy.clear();
			dropFile(record, 0, record.file);
		}
		for (const auto &[id, replaced] : versions) {
			eraseVersion(peer, id, replaced);
		}
		auto &records = chat(peer).records;
		for (const auto id : copies) {
			if (const auto i = records.find(id); i != end(records)) {
				dropCopyPart(peer, i->second);
			}
		}
	}
	[[maybe_unused]] const auto saved = syncApplied();
}

// The device was disconnected by somebody else: what only it had is passed
// as this device's own.
void State::syncTakeBack() {
	for (const auto peer : chatsWithGone()) {
		for (auto &[id, record] : chat(peer).records) {
			if (Sync::TakeBack(record)) {
				touch(peer, id);
			}
		}
	}
	[[maybe_unused]] const auto saved = syncApplied();
}

void State::syncFileFailed(const Sync::Target &target, bool gone) {
	const auto found = find(target);
	if (!found.record || !gone) {
		return;
	}
	const auto version = found.version ? found.version->replaced : 0;
	(found.version ? found.version->file : found.record->file) = std::nullopt;
	dropStoredIf(*found.record, [&](const Stored &entry) {
		return (entry.version == version) && IsFromSync(entry);
	});
	touch(found.peer, found.record->id);
}

bool State::syncApplied() {
	const auto unread = base::take(_syncUnread);
	auto histories = base::flat_set<not_null<History*>>();
	auto rows = base::flat_set<std::pair<PeerId, MsgId>>();
	auto repeat = base::flat_set<PeerId>();
	for (const auto &[peer, id] : base::take(_touched)) {
		const auto &records = chat(peer).records;
		const auto i = records.find(id);
		const auto record = (i != end(records)) ? &i->second : nullptr;
		if (record
			&& ((record->flags & (RecordFlag::Repeat | RecordFlag::FileRepeat))
				|| ranges::any_of(record->versions, [](const Version &e) {
					return (e.flags & (VersionFlag::VersionRepeat
						| VersionFlag::VersionFileRepeat)) != 0;
				}))) {
			repeat.emplace(peer);
		}
		const auto history = _session->data().historyLoaded(peer);
		if (!history) {
			continue;
		}
		const auto topic = record ? record->topicRootId : MsgId();
		if (_storing.contains(std::make_pair(peer, id))) {
			continue; // mediaKnown() shows it.
		}
		destroyCopy(peer, id);
		histories.emplace(history);
		rows.emplace(peer, topic);
		if (record && chat(peer).restored && showsNow(peer, *record)) {
			restoreOne(history, *record);
		}
	}
	for (const auto &history : histories) {
		if (chat(history->peer->id).restored) {
			history->checkLocalMessages();
		}
	}
	for (const auto &[peer, topic] : rows) {
		if (const auto history = _session->data().historyLoaded(peer)) {
			refreshRow(history, topic);
		}
	}
	const auto result = save(true) && !unread;
	if (result) {
		const auto never = std::numeric_limits<TimeId>::max();
		for (const auto peer : repeat) {
			for (const auto &own : syncOwn(peer, never)) {
				syncPass(peer, own);
			}
		}
	}
	return result;
}

// ---------------------------------------------------------------------- files

std::vector<Stored> State::syncFileParts(const Found &found) {
	if (!found.record) {
		return {};
	}
	const auto &record = *found.record;
	const auto version = found.version;
	const auto replaced = version ? version->replaced : 0;
	if (version
		? (version->flags & VersionFlag::VersionOfPreview)
		: (record.flags & RecordFlag::OfPreview)) {
		return {};
	}
	const auto &serialized = version ? version->media : record.media;
	const auto own = DeserializeMedia(_session, serialized);
	const auto main = MainKey(own.photo, own.document);
	auto result = std::vector<Stored>();
	auto chunks = std::vector<Stored>();
	auto size = int64();
	for (const auto &entry : record.stored) {
		if (main && entry.in == StoredIn::Cache && entry.key == *main) {
			return { entry };
		} else if (entry.version == replaced
			&& entry.in == StoredIn::File
			&& (IsFromSync(entry)
				|| (own.document
					&& entry.key.low == uint64(own.document->id)))) {
			chunks.push_back(entry);
			size += entry.size;
		}
	}
	ranges::sort(chunks, ranges::less(), [](const Stored &entry) {
		return std::make_pair(entry.key.low, entry.key.high);
	});
	// Both of our own and from another device: the first of them is whole.
	const auto two = !chunks.empty()
		&& (chunks.front().key.low != chunks.back().key.low);
	if (two) {
		const auto id = chunks.front().key.low;
		chunks.erase(ranges::remove_if(chunks, [&](const Stored &entry) {
			return (entry.key.low != id);
		}), end(chunks));
		size = 0;
		for (const auto &entry : chunks) {
			size += entry.size;
		}
	}
	const auto whole = (!chunks.empty() && IsFromSync(chunks.front()))
		|| (own.document && size == own.document->size);
	return whole ? chunks : std::vector<Stored>();
}

int64 State::syncFileSize(const Sync::Target &target, bool again) {
	const auto found = find(target);
	const auto &file = !found.record
		? std::optional<Sync::File>()
		: found.version
		? found.version->file
		: found.record->file;
	if ((file && !again) || !found.record) {
		return 0;
	}
	const auto version = found.version;
	const auto &record = *found.record;
	const auto flags = version ? version->flags : record.flags;
	const auto &about = version ? version->about : record.about;
	if (flags & (version
		? (quint32(VersionFlag::VersionMediaErased)
			| VersionFlag::VersionMediaHidden
			| VersionFlag::VersionFileGone)
		: (quint32(RecordFlag::MediaErased)
			| RecordFlag::MediaHidden
			| RecordFlag::FileGone))) {
		return 0;
	} else if (!about || about->kind == Sync::MediaKind::Sticker) {
		return 0;
	}
	const auto large = (about->kind == Sync::MediaKind::Video)
		|| (about->kind == Sync::MediaKind::File);
	auto result = int64();
	for (const auto &entry : syncFileParts(found)) {
		result += entry.size;
	}
	return (result <= (large ? kUploadLimitLarge : kUploadLimit))
		? result
		: 0;
}

void State::syncFileRead(
		const Sync::Target &target,
		int64 offset,
		int length,
		Fn<void(std::optional<QByteArray>)> done) {
	struct Piece {
		Storage::Cache::Key key;
		int from = 0;
		int size = 0;
	};
	const auto parts = syncFileParts(find(target));
	auto pieces = std::vector<Piece>();
	auto start = int64();
	auto left = length;
	for (const auto &part : parts) {
		const auto from = offset - start;
		if (left > 0 && from >= 0 && from < part.size) {
			const auto size = int(std::min(int64(left), part.size - from));
			pieces.push_back({ part.key, int(from), size });
			offset += size;
			left -= size;
		}
		start += part.size;
	}
	if (left || length <= 0) {
		done(std::nullopt);
		return;
	}
	// The last one read is asked for piece by piece.
	const auto weak = base::make_weak(this);
	const auto result = std::make_shared<QByteArray>();
	const auto next = std::make_shared<Fn<void(int)>>();
	const auto took = [=](int index, const QByteArray &bytes) {
		const auto &piece = pieces[index];
		if (bytes.size() < piece.from + piece.size) {
			*next = nullptr;
			done(std::nullopt);
			return;
		}
		result->append(bytes.constData() + piece.from, piece.size);
		if (index + 1 < int(pieces.size())) {
			const auto onstack = *next;
			onstack(index + 1);
		} else {
			*next = nullptr;
			done(*result);
		}
	};
	*next = [=](int index) {
		const auto key = pieces[index].key;
		if (_lastReadKey == key && !_lastRead.isEmpty()) {
			const auto bytes = _lastRead;
			took(index, bytes);
			return;
		}
		readChunk(key, [=](QByteArray &&bytes) {
			crl::on_main(weak, [=, bytes = std::move(bytes)] {
				_lastReadKey = key;
				_lastRead = bytes;
				took(index, bytes);
			});
		});
	};
	const auto first = *next;
	first(0);
}

void State::syncDownloaded(
		const Sync::File &file,
		Fn<QByteArray(int64 offset, int length)> read,
		Fn<void(bool)> done) {
	const auto weak = base::make_weak(this);
	const auto document = MediaIdFor(file.blob);
	const auto count = int((file.size + kFileChunk - 1) / kFileChunk);
	const auto next = std::make_shared<Fn<void(int)>>();
	const auto finish = [=](bool result) {
		*next = nullptr;
		done(result);
	};
	const auto apply = [=] {
		const auto found = find(file.target);
		auto chunks = std::vector<Stored>();
		const auto version = found.version;
		const auto &about = !found.record
			? std::optional<Sync::Media>()
			: version
			? version->about
			: found.record->about;
		for (auto i = 0; i != count; ++i) {
			chunks.push_back({
				.key = ChunkKey(document, i),
				.size = std::min(
					kFileChunk,
					int64(file.size) - i * kFileChunk),
				.in = StoredIn::File,
				.kind = about
					? Sync::UsageFrom(about->kind)
					: UsageKind::File,
				.version = version ? version->replaced : TimeId(),
			});
		}
		const auto &wanted = !found.record
			? std::optional<Sync::File>()
			: version
			? version->file
			: found.record->file;
		if (!found.record || !about || wanted != file) {
			release(chunks); // It was erased meanwhile.
			finish(true);
			return;
		}
		auto &stored = found.record->stored;
		for (const auto &chunk : chunks) {
			if (!ranges::contains(stored, chunk)) {
				stored.push_back(chunk);
			}
		}
		_files[document] = { found.peer, found.record->id };
		touch(found.peer, found.record->id);
		finish(true);
	};
	*next = [=](int index) {
		if (index >= count) {
			apply();
			return;
		}
		crl::async([=] {
			const auto offset = index * kFileChunk;
			const auto size = std::min(kFileChunk, int64(file.size) - offset);
			auto bytes = read(offset, int(size));
			crl::on_main(weak, [=, bytes = std::move(bytes)]() mutable {
				if (bytes.size() != size) {
					// Its rows go with this event, so it begins anew. If the
					// disk always fails, the person can ask for it later.
					const auto found = find(file.target);
					const auto &wanted = !found.record
						? std::optional<Sync::File>()
						: found.version
						? found.version->file
						: found.record->file;
					if (_sync
						&& wanted == file
						&& ++_shortReads[file.blob] <= kShortReads) {
						_sync->download(file);
					}
					finish(true);
					return;
				}
				media().put(
					ChunkKey(document, index),
					std::move(bytes),
					[=](Storage::Cache::Error error) {
						const auto good = (error.type
							== Storage::Cache::Error::Type::None);
						crl::on_main(weak, [=] {
							if (!good) {
								finish(false);
							} else if (const auto onstack = *next) {
								onstack(index + 1);
							}
						});
					});
			});
		});
	};
	const auto first = *next;
	first(0);
}

bool State::syncDownload(PeerId peer, MsgId id, TimeId version) {
	if (!_sync) {
		return false;
	}
	const auto &records = chat(peer).records;
	const auto i = records.find(id);
	if (i == end(records)) {
		return false;
	}
	const auto j = ranges::find(
		i->second.versions,
		version,
		&Version::replaced);
	if (version && j == end(i->second.versions)) {
		return false;
	}
	const auto &file = version ? j->file : i->second.file;
	if (!file) {
		return false;
	}
	_sync->download(*file);
	return true;
}

// ----------------------------------------------------------------- media shown

DocumentData *State::syncDocument(
		DocumentId id,
		TimeId date,
		const Sync::Media &about,
		int64 size) {
	const auto i = _syncDocuments.find(id);
	if (i != end(_syncDocuments)) {
		return i->second;
	}
	const auto preview = about.preview.value_or(QByteArray());
	const auto result = _session->data().document(
		id,
		uint64(), // access
		QByteArray(),
		date,
		AttributesFor(about),
		about.mime.value_or(u"application/octet-stream"_q),
		InlineImageLocation{ preview },
		ImageWithLocation(),
		ImageWithLocation(),
		false, // isPremiumSticker
		0, // dc
		size);
	_syncDocuments.emplace(id, result);
	return result;
}

void State::loadSyncPhotos(const Record &record, Fn<void()> done) {
	struct Wanted {
		PhotoId id = 0;
		std::vector<Storage::Cache::Key> chunks;
		QByteArray preview;
	};
	auto wanted = std::vector<Wanted>();
	auto total = int64();
	for (const auto &entry : record.stored) {
		if (!IsFromSync(entry)
			|| entry.kind != UsageKind::Photo
			|| _syncPhotos.contains(entry.key.low)) {
			continue;
		}
		auto i = ranges::find(wanted, PhotoId(entry.key.low), &Wanted::id);
		if (i == end(wanted)) {
			wanted.push_back({ .id = entry.key.low });
			i = end(wanted) - 1;
			if (!entry.version && record.about) {
				i->preview = record.about->preview.value_or(QByteArray());
			}
		}
		total += entry.size;
		i->chunks.push_back(entry.key);
	}
	if (wanted.empty() || total > kMaxPhotoSize) {
		done();
		return;
	}
	const auto weak = base::make_weak(this);
	const auto date = record.date;
	const auto left = std::make_shared<int>(int(wanted.size()));
	for (auto &photo : wanted) {
		ranges::sort(photo.chunks, ranges::less(), &Storage::Cache::Key::high);
		const auto bytes = std::make_shared<QByteArray>();
		const auto waits = std::make_shared<int>(int(photo.chunks.size()));
		const auto read = [=] {
			auto image = Images::Read({
				.content = *bytes,
				.maxSize = QSize(kMaxPhotoSide, kMaxPhotoSide),
			}).image;
			crl::on_main(weak, [=, image = std::move(image)] {
				if (!image.isNull()) {
					const auto id = photo.id;
					const auto full = Images::FromImageInMemory(
						image,
						"JPG",
						*bytes);
					_syncPhotos.emplace(id, _session->data().photo(
						id,
						uint64(), // access
						QByteArray(),
						date,
						0, // dc
						false, // hasStickers
						photo.preview,
						ImageWithLocation(),
						ImageWithLocation(),
						full,
						ImageWithLocation(),
						ImageWithLocation(),
						crl::time(0)));
				}
				if (!--*left) {
					done();
				}
			});
		};
		// They come one after another, on the thread of the database.
		for (const auto &key : photo.chunks) {
			readChunk(key, [=](QByteArray &&part) {
				bytes->append(part);
				if (!--*waits) {
					crl::async(read);
				}
			});
		}
	}
}

ShownMedia State::shownMedia(const Record &record) {
	using Instead = ShownMedia::Instead;
	const auto hidden = quint32(RecordFlag::MediaErased)
		| RecordFlag::MediaHidden
		| RecordFlag::FileGone;
	const auto spoiler = record.about && record.about->spoiler;
	const auto lost = (record.flags & RecordFlag::MediaRemoved) != 0;
	if (record.flags & hidden) {
		return { .instead = Instead::Removed };
	} else if (!lost) {
		if (const auto own = DeserializeMedia(_session, record.media)) {
			return { .media = own, .spoiler = spoiler };
		}
	}
	for (const auto &entry : record.stored) {
		if (entry.version || !IsFromSync(entry) || !record.about) {
			continue;
		} else if (entry.kind != UsageKind::Photo) {
			auto size = int64();
			for (const auto &other : record.stored) {
				size += (other.key.low == entry.key.low) ? other.size : 0;
			}
			return {
				.media = { .document = syncDocument(
					entry.key.low,
					record.date,
					*record.about,
					size) },
				.spoiler = spoiler,
			};
		}
		const auto i = _syncPhotos.find(entry.key.low);
		return (i != end(_syncPhotos))
			? ShownMedia{ .media = { .photo = i->second }, .spoiler = spoiler }
			: ShownMedia{ .instead = Instead::Removed };
	}
	return { .instead = (record.about && record.file)
		? Instead::OnServer
		: lost
		? Instead::Removed
		: (record.about && (record.flags & RecordFlag::Foreign))
		? Instead::Elsewhere
		: Instead::Nothing };
}

ShownMedia State::shownMedia(const Record &record, const Version &version) {
	// The same rules, of the version as if it were a copy.
	auto copy = Record{
		.id = record.id,
		.date = record.date,
		.media = version.media,
		.kind = version.kind,
		.about = version.about,
		.file = version.file,
	};
	const auto take = [&](VersionFlag from, RecordFlag to) {
		if (version.flags & from) {
			copy.flags |= to;
		}
	};
	take(VersionFlag::VersionForeign, RecordFlag::Foreign);
	take(VersionFlag::VersionMediaErased, RecordFlag::MediaErased);
	take(VersionFlag::VersionMediaHidden, RecordFlag::MediaHidden);
	take(VersionFlag::VersionFileGone, RecordFlag::FileGone);
	if (version.mediaRemoved) {
		copy.flags |= RecordFlag::MediaRemoved;
	} else if (const auto own = DeserializeMedia(_session, version.media)
		; own && !mediaKept(
			record,
			version.replaced,
			own.photo,
			own.document)) {
		copy.flags |= RecordFlag::MediaRemoved;
	}
	for (auto entry : record.stored) {
		if (entry.version == version.replaced) {
			entry.version = 0;
			copy.stored.push_back(entry);
		}
	}
	return shownMedia(copy);
}

} // namespace TGHub::MessageHistory
