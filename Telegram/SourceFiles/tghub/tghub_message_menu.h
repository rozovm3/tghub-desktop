/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

class HistoryItem;

namespace ChatHelpers {
class Show;
} // namespace ChatHelpers

namespace Ui {
class PopupMenu;
} // namespace Ui

// Our items of the message menu, each one has its switch in Settings >
// TGHub > "Behavior" > "Menu items".
namespace TGHub::MessageMenu {

struct Request {
	HistoryItem *item = nullptr;
	// The part of the album under the cursor, for "Details".
	HistoryItem *part = nullptr;
	// The whole album and not only this part of it.
	bool asGroup = false;
	// There is a chat to repeat the message to.
	bool canRepeat = false;
	// The comments that are open, "Repeat" sends there.
	MsgId commentsRootId = 0;
};

// "Save to Saved Messages", right after the official "Forward".
void AddSaveAction(
	not_null<Ui::PopupMenu*> menu,
	const Request &request,
	std::shared_ptr<ChatHelpers::Show> show);

// "Repeat", "Clear", "Edit history", "Details" in a row, before the
// official "Delete" and "Report".
void AddOwnActions(
	not_null<Ui::PopupMenu*> menu,
	const Request &request,
	std::shared_ptr<ChatHelpers::Show> show);

// The official items.
[[nodiscard]] bool ShowsCopyPhoto(const HistoryItem *item);
[[nodiscard]] bool ShowsReport(not_null<const HistoryItem*> item);

} // namespace TGHub::MessageMenu
