/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_msg_id.h"

class History;
class HistoryItem;
class QPainter;
struct HistoryMessageEdition;

namespace Main {
class Account;
class Domain;
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
class Show;
} // namespace Ui

// Deleted and edited message history, see docs/spec/message-history.md of
// the TGHub repository. A deleted message is kept in an encrypted archive
// in the account folder and shown in its chat as a local copy with a
// client-side id, which nothing sends to the server.
namespace TGHub::MessageHistory {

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

// I cleared the history or deleted the chat locally: forget the chat.
void Cleared(not_null<History*> history);

// An edit of an existing message arrived, before it is applied.
void Edited(
	not_null<HistoryItem*> item,
	const HistoryMessageEdition &edition);

// The history checks its local messages: put the archived ones in.
void Restore(not_null<History*> history);

[[nodiscard]] bool IsCopy(not_null<const HistoryItem*> item);

// Text before the time in the bottom info, empty to keep Telegram's.
[[nodiscard]] QString DateLabel(
	not_null<const HistoryItem*> item,
	bool edited);

// Paints a copy semi-transparent while it lives, if the setting is on.
class TranslucentScope final {
public:
	TranslucentScope(QPainter &p, not_null<const HistoryItem*> item);
	~TranslucentScope();

private:
	QPainter *_painter = nullptr;
	float64 _was = 1.;

};

// Self-destructing media I received stays: its "viewed" mark doesn't leave
// this device and it doesn't burn after its timer.
[[nodiscard]] bool HoldsSelfDestruct(not_null<const HistoryItem*> item);

// "Edit history", if the message has earlier versions, and "Mark as
// viewed" for held self-destructing media, in the message context menu.
void AddMessageActions(
	not_null<Ui::PopupMenu*> menu,
	HistoryItem *item,
	std::shared_ptr<Ui::Show> show);

} // namespace TGHub::MessageHistory
