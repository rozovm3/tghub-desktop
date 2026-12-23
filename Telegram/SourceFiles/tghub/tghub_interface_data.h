/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

class PeerData;
class QPainter;
class UserData;

namespace Main {
class Session;
} // namespace Main

namespace HistoryView {
class Element;
} // namespace HistoryView

namespace TGHub::Interface {

// Reads tdata/tghub_interface.json, there is nothing personal in it. After
// that saves the changes and refreshes what is already on the screen.
void Start();

// The id in the chosen form, that of Telegram API while ids are hidden.
[[nodiscard]] QString FormatPeerId(not_null<const PeerData*> peer);

// "123456789 · DC 2" for the profile, empty while ids are hidden.
[[nodiscard]] rpl::producer<TextWithEntities> PeerIdValue(
	not_null<PeerData*> peer);

// While my number is hidden: my username or "Number hidden" instead of it.
[[nodiscard]] rpl::producer<TextWithEntities> OwnPhoneValue(
	not_null<UserData*> self,
	rpl::producer<TextWithEntities> phone);

// The same for the row with the number. It is empty and so not shown where
// the username has an own row. The numbers of others don't change.
[[nodiscard]] rpl::producer<TextWithEntities> OwnPhoneRowValue(
	not_null<UserData*> user,
	rpl::producer<TextWithEntities> phone,
	bool withUsernameRow);

// For "Is this your number?": while my number is hidden only the country
// code and the last two digits are left.
[[nodiscard]] QString OwnPhoneHint(const QString &phone);

// The green dot of the chats list, on a userpic in a group.
void PaintOnlineDot(
	QPainter &p,
	not_null<HistoryView::Element*> view,
	not_null<PeerData*> from,
	int left,
	int top,
	int size);

} // namespace TGHub::Interface
