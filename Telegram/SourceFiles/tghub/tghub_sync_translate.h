/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once
#pragma once

#include "tghub/tghub_message_record.h"

// What is saved here to the records of tghub-sync-core and back, by
// docs/spec/sync-clients.md. What this client doesn't keep stays empty.
namespace TGHub::Sync {

// Nothing for chats of no kind that the other devices know.
[[nodiscard]] std::optional<Peer> PeerFrom(PeerId id);
[[nodiscard]] PeerId PeerTo(const Peer &peer);

// Whether the messages of a chat go to the other devices at all: neither
// login codes, nor one's own notes, nor what @BotFather says.
[[nodiscard]] bool Travels(PeerId chat, UserId self);

[[nodiscard]] Text TextFrom(const TextWithEntities &text);
[[nodiscard]] TextWithEntities TextTo(const Text &text, UserId self);

[[nodiscard]] std::optional<MsgKey> KeyFrom(
	PeerId chat,
	const MessageHistory::Record &record);
[[nodiscard]] std::optional<VersionKey> KeyFrom(
	PeerId chat,
	const MessageHistory::Record &record,
	const MessageHistory::Version &version);
[[nodiscard]] VersionKey KeyFrom(const Version &version);

// Nothing if the message has no name that all devices share.
[[nodiscard]] std::optional<Copy> CopyFrom(
	PeerId chat,
	const MessageHistory::Record &record);
[[nodiscard]] std::optional<Version> VersionFrom(
	PeerId chat,
	const MessageHistory::Record &record,
	const MessageHistory::Version &version);

// The joined state in place of what is known here. Versions, kept files
// and what this device remembers of the copy stay.
void Apply(
	MessageHistory::Record &record,
	const Copy &copy,
	UserId self);
// Whether these facts are a reason to keep a copy. None implies another.
[[nodiscard]] bool IsCopy(uint32 facts);

// Before Apply(): if the text that comes is another one, the text saved here
// stays among the versions, so that both are shown.
void KeepOtherText(
	MessageHistory::Record &record,
	const Copy &copy,
	TimeId now);

// What came doesn't count any more: a copy that this device has saved gets
// its own text back, the other one is hidden.
void ReturnOwnText(
	MessageHistory::Record &record,
	TimeId now,
	const QStringList &by = {});

// The copy doesn't count any more, it came from one of these devices. Own
// ones stay and are to be passed once more, the others are hidden with all
// their texts.
void LoseCopy(
	MessageHistory::Record &record,
	TimeId now,
	const QStringList &by);

// The person wants it all the same: as if this device had saved it. False if
// nothing was hidden.
bool TakeBack(MessageHistory::Record &record);

[[nodiscard]] MessageHistory::Version VersionTo(
	const Version &version,
	UserId self);

[[nodiscard]] MessageHistory::UsageKind UsageFrom(MediaKind kind);
[[nodiscard]] std::vector<MediaKind> KindsFrom(
	const std::vector<MessageHistory::UsageKind> &kinds);

// Sorted, without repetitions and in parts that the server takes even when
// the space is used up.
[[nodiscard]] std::vector<EraseMessages> Erasing(
	const Peer &peer,
	std::vector<MsgId> ids,
	std::optional<uint32> until);
[[nodiscard]] std::vector<EraseVersions> Erasing(
	const Peer &peer,
	std::vector<VersionKey> keys);
[[nodiscard]] std::vector<EraseMedia> ErasingMedia(
	const Peer &peer,
	std::vector<MsgId> ids,
	std::vector<MediaKind> kinds,
	std::optional<uint32> until);

} // namespace TGHub::Sync
