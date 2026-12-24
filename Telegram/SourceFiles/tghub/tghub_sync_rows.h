/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "tghub/tghub_sync_types.h"
#include "storage/storage_encryption.h"

#include <QtCore/QFile>

#include <map>
#include <memory>

// The rows of the engine and of its host: one table from bytes to bytes in
// one encrypted file. A transaction is appended to it, so a small change costs
// a small write; the file is written anew when most of it is out of date.
//
// Every transaction carries a keyed hash over itself and all before it. What
// the application was writing when it died is dropped at the next opening.
namespace TGHub::Sync {

// Wraps a key with what the system has for keys (DPAPI on Windows), so that
// the files alone are not enough. Nothing: impossible here.
[[nodiscard]] std::optional<QByteArray> WrapSecret(const QByteArray &value);
[[nodiscard]] std::optional<QByteArray> UnwrapSecret(
	const QByteArray &value);

// Bytes from the system's generator for secrets.
[[nodiscard]] bool FillRandom(void *data, std::size_t size);

// Waits until what was written to the file is on the disk.
[[nodiscard]] bool FlushToDisk(QFile &file);

class Rows final {
public:
	enum class Result {
		Success,
		Failed, // Can't read or write now, the file may be good.
		Damaged,
	};

	Rows(const QString &folder, Storage::EncryptionKey key);
	~Rows();

	[[nodiscard]] static bool Exist(const QString &folder);
	static void Erase(const QString &folder);

	// Creates an empty table if there is none.
	[[nodiscard]] Result open();
	void close();

	// Without the lazy ones. Secrets are unwrapped: if the system can't do
	// it now, that is a failure, not an empty table.
	[[nodiscard]] Result each(
		const std::function<void(const QByteArray&, const QByteArray&)> &);
	[[nodiscard]] std::optional<QByteArray> value(const QByteArray &key);
	[[nodiscard]] bool has(const QByteArray &key) const;

	// All or nothing.
	[[nodiscard]] bool save(const std::vector<RowChange> &changes);
	[[nodiscard]] bool flush();

	[[nodiscard]] qint64 fileSize() const;

private:
	struct Place {
		qint64 offset = 0;
		int size = 0;
		RowClass type = RowClass::Plain;
	};
	struct Item {
		QByteArray key;
		std::optional<QByteArray> value; // Wrapped, if it is a secret.
		RowClass type = RowClass::Plain;
	};

	[[nodiscard]] bool create(QFile &file);
	[[nodiscard]] bool append(
		QFile &file,
		const std::vector<Item> &items,
		bool last,
		std::map<QByteArray, Place> &places);
	[[nodiscard]] Result readAll();
	[[nodiscard]] std::optional<QByteArray> read(const Place &place);
	[[nodiscard]] bool compact();
	[[nodiscard]] bool needCompact() const;
	void apply(std::map<QByteArray, Place> &&places);

	const QString _folder;
	const Storage::EncryptionKey _key;

	std::unique_ptr<QFile> _file;
	std::optional<Storage::CtrState> _state;
	bytes::vector _macKey;
	bytes::vector _mac;
	qint64 _end = 0; // Of the good transactions, after the header.

	std::map<QByteArray, Place> _places;
	qint64 _live = 0;
	bool _hadSecrets = false; // Deleted secrets are still in the file.
	bool _dirty = false;

};

} // namespace TGHub::Sync
