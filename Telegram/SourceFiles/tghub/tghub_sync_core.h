/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace TGHub {

// The TGHub Sync client core (Rust, https://github.com/rozovm3/tghub-sync-core),
// linked through the tdesktop_rust archive. Stage 0.5 only proves the
// integration: "TGHub Sync core 0.1.0 · self-test OK", computed once.
[[nodiscard]] QString SyncCoreStatus();

} // namespace TGHub
