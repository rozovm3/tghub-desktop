/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_msg_id.h"

struct TextWithEntities;

namespace Window {
class SessionController;
} // namespace Window

// TGHub Sync links in messages, for the hooks in official files.
namespace TGHub::Sync {

// tghub-sync://join and tghub-sync://server become links, as Telegram knows
// nothing of them.
[[nodiscard]] TextWithEntities WithLinks(TextWithEntities text);

// Pressed: true if it was one of ours. Nothing is sent before the choice in
// the box this opens.
[[nodiscard]] bool HandleLink(const QString &url, const QVariant &context);

// "On the Sync server" in place of the media of a copy or a version.
[[nodiscard]] QString DownloadLink(PeerId peer, ::MsgId id, TimeId version);
[[nodiscard]] QString DownloadLinkExpression();
bool HandleDownload(
	Window::SessionController *controller,
	const QString &peer,
	const QString &id,
	const QString &version);

} // namespace TGHub::Sync
