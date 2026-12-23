/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/flat_map.h"
#include "base/flat_set.h"
#include "mtproto/mtproto_auth_key.h"

namespace Storage::details {
struct EncryptedDescriptor;
} // namespace Storage::details

namespace TGHub::MessageHistory {

// The encrypted files of the saved messages. What is there and couldn't be
// read is never written over or removed.
class ArchiveFiles final {
public:
	enum class Result {
		Missing,
		Good,

		// The file is kept under another name, what could be read before the
		// damage was given.
		Damaged,

		// It can't be opened now, or a newer version has written it. What was
		// given isn't to be used. Until it is read write() and clear() refuse.
		Unread,
	};

	// Gets the stream after the version. False: the content is bad.
	using Parse = Fn<bool(QDataStream &stream, quint32 version)>;

	ArchiveFiles(const QString &folder, MTP::AuthKeyPtr key);

	[[nodiscard]] Result read(
		const QString &name,
		quint32 newestVersion,
		const Parse &parse);
	[[nodiscard]] bool newer(const QString &name) const;

	// Without "sync" it is only told whether it may be written.
	bool write(
		const QString &name,
		Storage::details::EncryptedDescriptor &data,
		bool sync = false);
	bool clear(const QString &name);

	// Files of chats that aren't among these.
	[[nodiscard]] int countUnknown(const base::flat_set<QString> &known) const;

	// What was saved for files that couldn't be read till the end.
	[[nodiscard]] std::vector<QString> listLater() const;
	[[nodiscard]] QString nameLater() const;

private:
	[[nodiscard]] bool putAside(const QString &name) const;

	const QString _folder;
	const MTP::AuthKeyPtr _key;
	base::flat_map<QString, bool> _unread; // Whether it is of a newer version.

};

// Whether no message has this media any more. Every chat is loaded for that:
// what one that can't be read has isn't known, so then the answer is no.
template <typename Chats, typename Load, typename Key>
[[nodiscard]] bool MayRemoveMedia(
		Chats &chats,
		const Load &load,
		const Key &key) {
	auto result = true;
	for (auto &[peer, chat] : chats) {
		if (!chat.loaded) {
			load(peer, chat);
		}
		result = result && !chat.unread;
	}
	return result && ranges::none_of(chats, [&](const auto &chat) {
		return ranges::any_of(chat.second.records, [&](const auto &record) {
			return ranges::any_of(record.second.stored, [&](const auto &e) {
				return (e.key == key);
			});
		});
	});
}

} // namespace TGHub::MessageHistory
