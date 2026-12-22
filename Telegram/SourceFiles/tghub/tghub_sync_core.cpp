/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_core.h"

#include "tghub/tghub_sync.h"

namespace TGHub {

QString SyncCoreStatus() {
	static const auto result = [] {
		const auto abi = tgsync_abi_version();
		if (abi != TGSYNC_ABI_VERSION) {
			return u"TGHub Sync core: ABI %1 != %2"_q
				.arg(abi)
				.arg(TGSYNC_ABI_VERSION);
		}
		const auto failure = tgsync_selftest();
		return u"TGHub Sync core "_q
			+ QString::fromUtf8(tgsync_version())
			+ (failure == 0
				? QString::fromUtf8(" \xC2\xB7 self-test OK")
				: QString::fromUtf8(" \xC2\xB7 self-test failed: %1")
					.arg(failure));
	}();
	return result;
}

} // namespace TGHub
