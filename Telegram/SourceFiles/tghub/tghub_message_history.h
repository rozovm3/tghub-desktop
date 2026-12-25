/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_msg_id.h"
#include "tghub/tghub_message_kinds.h"
#include "tghub/tghub_saving.h"

class DocumentData;
class History;
class HistoryItem;
class PeerData;
class QPainter;
struct HistoryMessageEdition;
struct TextWithEntities;

namespace Data {
class ForumTopic;
} // namespace Data

namespace Main {
class Account;
class Domain;
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
class Show;
} // namespace Ui

namespace Ui::Menu {
struct MenuCallback;
} // namespace Ui::Menu

namespace Window {
class SessionController;
} // namespace Window

namespace ChatHelpers {
class Show;
} // namespace ChatHelpers

namespace Media::Streaming {
class Loader;
} // namespace Media::Streaming

// Deleted and edited message history, see docs/spec/message-history.md of
// the TGHub repository. A deleted message is kept in an encrypted archive
// in the account folder and shown in its chat as a local copy with a
// client-side id, which nothing sends to the server.
namespace TGHub::MessageHistory {

struct ChatUsage {
	PeerId peer = 0;
	// As the chat was when its messages were kept: a channel that isn't
	// loaded now would look like a group.
	Saving::Kind kind = Saving::Kind::Private;
	std::array<int64, kUsageKindCount> sizes = {};

	[[nodiscard]] int64 total() const {
		auto result = int64();
		for (const auto size : sizes) {
			result += size;
		}
		return result;
	}
};

void Start(not_null<Main::Session*> session);
void EraseStorage(not_null<Main::Account*> account);
void EraseDomainStorage(
	not_null<Main::Domain*> domain,
	const QString &dataName);

// Hooks: the server deleted these messages, their auto-delete timer
// expired or the channel history was cleared. Called before they are
// destroyed.
void Deleted(const std::vector<not_null<HistoryItem*>> &items);

// I delete these messages from this device. Called before they are
// destroyed. Our copies among them leave the archive, real ones are kept
// only inside a KeepForMe scope.
void DeletedByMe(const std::vector<not_null<HistoryItem*>> &items);

// Whether the delete box of these messages offers "Keep for me".
[[nodiscard]] bool CanKeepForMe(
	not_null<Main::Session*> session,
	const std::vector<FullMsgId> &ids);

// "Keep for me" checkbox of the delete box, while it deletes.
class KeepForMe final {
public:
	explicit KeepForMe(bool keep);
	~KeepForMe();

private:
	bool _was = false;

};

// Whether the delete box asks if saved messages are to be erased on all
// devices: some of these are, and TGHub Sync is connected.
[[nodiscard]] bool CanEraseEverywhere(
	not_null<Main::Session*> session,
	const std::vector<FullMsgId> &ids);

// The answer, while the box deletes.
class EraseEverywhere final {
public:
	explicit EraseEverywhere(bool everywhere);
	~EraseEverywhere();

private:
	bool _was = false;

};

// Asks whether to erase and, with TGHub Sync, on which devices.
void ConfirmErase(
	std::shared_ptr<Ui::Show> show,
	not_null<Main::Session*> session,
	rpl::producer<QString> text,
	rpl::producer<QString> confirm,
	Fn<void(bool everywhere)> erase);

// The server took a message of mine. The message keeps its local date, but
// all devices know it by this one.
void SentWithDate(not_null<const HistoryItem*> item, TimeId date);

// A kept copy of a protected message: its text can be copied, nothing of it
// is saved or sent anywhere.
[[nodiscard]] bool IsProtectedCopy(not_null<const HistoryItem*> item);

// The file came from TGHub Sync and only our archive has it.
[[nodiscard]] bool FromSync(not_null<const DocumentData*> document);

// I cleared the history, deleted the chat or left it. What is kept stays
// (as in AyuGram): the copies come back in the chat, only "Clear deleted",
// "Storage usage" and logging out erase them. What this deletes now isn't
// kept.
void Cleared(not_null<History*> history);

// I am leaving a channel, its history is only unloaded: for TGHub Sync.
void Left(not_null<History*> history);

// An edit of an existing message arrived, before it is applied.
void Edited(
	not_null<HistoryItem*> item,
	const HistoryMessageEdition &edition);

// What my message was before its media was replaced: this is shown while
// the new one uploads. Lives while the answer of the server is applied.
class BeforeEdit final {
public:
	explicit BeforeEdit(HistoryItem *item);
	~BeforeEdit();

	struct Was;

private:
	std::unique_ptr<Was> _data;

};

// The history checks its local messages: put the archived ones in.
void Restore(not_null<History*> history);

[[nodiscard]] bool IsCopy(not_null<const HistoryItem*> item);

// The id the message had on the server, zero if it isn't a copy.
[[nodiscard]] MsgId CopyOriginalId(not_null<const HistoryItem*> item);

// A message is being destroyed: from now on it isn't a copy.
void CopyRemoved(not_null<const HistoryItem*> item);

// The row of a chat or a topic in the chats list goes on showing a deleted
// message we keep until a newer one comes: the copy of the newest kept
// message, if it is newer than the last message, otherwise null. Only the
// row looks at it: Telegram's last message, unread counters and read state
// don't change. A copy that isn't in the memory yet is created a bit later
// and calls tghubRefreshChatListCopy().
[[nodiscard]] HistoryItem *ChatListCopy(not_null<const History*> history);
[[nodiscard]] HistoryItem *ChatListCopy(
	not_null<const Data::ForumTopic*> topic);

// Text before the time in the bottom info, empty to keep Telegram's.
[[nodiscard]] QString DateLabel(
	not_null<const HistoryItem*> item,
	bool edited);

// Paints a copy semi-transparent while it lives, if the setting is on. An
// album with both kept and live messages is painted by parts.
class TranslucentScope final {
public:
	TranslucentScope(
		QPainter &p,
		not_null<const HistoryItem*> item,
		bool albumPart = false);
	~TranslucentScope();

private:
	QPainter *_painter = nullptr;
	float64 _was = 1.;

};

// Self-destructing media I received stays: its "viewed" mark doesn't leave
// this device and it doesn't burn after its timer. It opens in the usual
// media viewer and can be saved like any media (as AyuGram Desktop), but
// it is still not forwarded or edited.
[[nodiscard]] bool HoldsSelfDestruct(not_null<const HistoryItem*> item);

// Instead of the hint that it will disappear, in the media viewer.
[[nodiscard]] rpl::producer<TextWithEntities> SelfDestructHint(bool video);

// "Edit history", if the message has earlier versions, and "Mark as
// viewed" for held self-destructing media, in the message context menu.
void AddMessageActions(
	not_null<Ui::PopupMenu*> menu,
	HistoryItem *item,
	std::shared_ptr<ChatHelpers::Show> show);

// Reads a kept copy of a downloaded file, when the file itself is gone.
[[nodiscard]] std::unique_ptr<Media::Streaming::Loader> SavedFileLoader(
	not_null<const DocumentData*> document);

// The "TGHub" submenu of the chat menu: "Deleted messages" if the chat has
// some, the chat's exceptions (tghub_exceptions.h), "Clear deleted".
void AddChatActions(
	const Ui::Menu::MenuCallback &addAction,
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

// What the archive takes, by chat, the largest first.
[[nodiscard]] std::vector<ChatUsage> CollectUsage(
	not_null<Main::Session*> session);

// Removes these kinds from one chat, or from all if peer is empty. Media
// leaves a placeholder, Text removes the saved messages themselves. False if
// some of it can't be read now and stays.
bool ClearUsage(
	not_null<Main::Session*> session,
	PeerId peer,
	const std::vector<UsageKind> &kinds,
	bool everywhere = false);

} // namespace TGHub::MessageHistory
