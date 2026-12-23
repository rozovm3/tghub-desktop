/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_archive_files.h"

#include "core/version.h"
#include "storage/details/storage_file_utilities.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QtEndian>

namespace TGHub::MessageHistory {
namespace {

using namespace Storage::details;

constexpr auto kMagicSize = 4;
constexpr auto kHeaderSize = kMagicSize + int(sizeof(qint32));
constexpr auto kSignatureSize = 16;
constexpr auto kKeySize = 16;

// A bigger difference in a damaged file is the damage.
constexpr auto kVersionsAhead = quint32(1000);

constexpr auto kPostfixes = std::array{ u's', u'0', u'1' };

struct Content {
	QByteArray data;
	bool whole = false;
	bool newer = false;
};

// In the order of Storage::details::ReadFile.
[[nodiscard]] QString FindFile(const QString &base) {
	const auto modern = base + u's';
	if (QFileInfo::exists(modern)) {
		return modern;
	}
	const auto first = QFileInfo(base + u'0');
	const auto second = QFileInfo(base + u'1');
	if (!first.exists() && !second.exists()) {
		return QString();
	}
	const auto useSecond = !first.exists()
		|| (second.exists() && first.lastModified() < second.lastModified());
	return (useSecond ? second : first).filePath();
}

// Storage::details::ReadEncryptedFile tells nothing about a damaged file.
[[nodiscard]] Content Decrypt(
		const QByteArray &bytes,
		const MTP::AuthKeyPtr &key) {
	if (bytes.size() < kHeaderSize || !bytes.startsWith("TDF$")) {
		return {};
	}
	auto app = qint32();
	memcpy(&app, bytes.constData() + kMagicSize, sizeof(app));

	auto result = Content();
	const auto size = int32(bytes.size() - kHeaderSize - kSignatureSize);
	if (size >= 0) {
		auto md5 = HashMd5();
		md5.feed(bytes.constData() + kHeaderSize, size);
		md5.feed(&size, sizeof(size));
		md5.feed(&app, sizeof(app));
		md5.feed(bytes.constData(), kMagicSize);
		result.whole = !memcmp(
			md5.result(),
			bytes.constData() + kHeaderSize + size,
			kSignatureSize);
	}
	if (result.whole && app > AppVersion) {
		result.newer = true;
		return result;
	}

	const auto from = kHeaderSize + int(sizeof(quint32));
	if (bytes.size() < from) {
		return result;
	}
	const auto available = quint32(bytes.size() - from);
	const auto told = qFromBigEndian<quint32>(bytes.constData() + kHeaderSize);
	const auto length = std::min(told, available);
	if (length <= kKeySize) {
		result.whole = false;
		return result;
	}

	// Up to the damage it is decrypted right, all after that is garbage.
	const auto encrypted = bytes.constData() + from;
	const auto full = (length - kKeySize) & ~quint32(0x0F);
	auto decrypted = QByteArray(full, Qt::Uninitialized);
	MTP::aesDecryptLocal(
		encrypted + kKeySize,
		decrypted.data(),
		full,
		key,
		encrypted);
	if (full < sizeof(quint32)) {
		result.whole = false;
		return result;
	}
	uchar sha1[20];
	if (memcmp(hashSha1(decrypted.constData(), full, sha1), encrypted, 16)) {
		result.whole = false;
	}
	auto dataSize = quint32();
	memcpy(&dataSize, decrypted.constData(), sizeof(dataSize));
	if (dataSize < sizeof(dataSize) || dataSize > full) {
		result.whole = false;
		dataSize = full;
	}
	result.data = decrypted.mid(
		sizeof(dataSize),
		dataSize - sizeof(dataSize));
	return result;
}

} // namespace

ArchiveFiles::ArchiveFiles(const QString &folder, MTP::AuthKeyPtr key)
: _folder(folder)
, _key(std::move(key)) {
}

auto ArchiveFiles::read(
		const QString &name,
		quint32 newestVersion,
		const Parse &parse) -> Result {
	const auto path = FindFile(_folder + name);
	if (path.isEmpty()) {
		_unread.remove(name);
		return Result::Missing;
	}
	const auto unread = [&](bool newer) {
		_unread[name] = newer;
		return Result::Unread;
	};
	auto file = QFile(path);
	if (!_key || !file.open(QIODevice::ReadOnly)) {
		return unread(false);
	}
	const auto size = file.size();
	const auto bytes = file.readAll();
	if (file.error() != QFileDevice::NoError || bytes.size() != size) {
		return unread(false);
	}
	file.close();

	const auto content = Decrypt(bytes, _key);
	if (content.newer) {
		return unread(true);
	}
	auto stream = QDataStream(content.data);
	stream.setVersion(QDataStream::Qt_5_1);
	auto version = quint32();
	stream >> version;
	if (version > newestVersion
		&& (content.whole || version - newestVersion < kVersionsAhead)) {
		return unread(true);
	}
	const auto parsed = version
		&& (version <= newestVersion)
		&& parse(stream, version)
		&& (stream.status() == QDataStream::Ok);
	if (parsed && content.whole) {
		_unread.remove(name);
		return Result::Good;
	} else if (!putAside(name)) {
		return unread(false);
	}
	_unread.remove(name);
	return Result::Damaged;
}

bool ArchiveFiles::newer(const QString &name) const {
	const auto i = _unread.find(name);
	return (i != end(_unread)) && i->second;
}

// Nothing is ever renamed over another file.
bool ArchiveFiles::putAside(const QString &name) const {
	for (const auto postfix : kPostfixes) {
		const auto path = _folder + name + postfix;
		if (!QFileInfo::exists(path)) {
			continue;
		}
		auto aside = QString();
		for (auto i = 1; aside.isEmpty() || QFileInfo::exists(aside); ++i) {
			aside = path + u".damaged"_q + QString::number(i);
		}
		if (!QFile::rename(path, aside)) {
			LOG(("TGHub Error: Could not put a damaged file aside."));
			return false;
		}
		LOG(("TGHub Error: A damaged file is kept as '%1'."
			).arg(QFileInfo(aside).fileName()));
	}
	return true;
}

bool ArchiveFiles::write(
		const QString &name,
		EncryptedDescriptor &data,
		bool sync) {
	if (!_key || _unread.contains(name)) {
		return false;
	}
	auto file = FileWriteDescriptor(name, _folder, sync);
	file.writeEncrypted(data, _key);
	return file.finish();
}

bool ArchiveFiles::clear(const QString &name) {
	if (_unread.contains(name)) {
		return false;
	}
	for (const auto postfix : kPostfixes) {
		QFile::remove(_folder + name + postfix);
	}
	return true;
}

int ArchiveFiles::countUnknown(const base::flat_set<QString> &known) const {
	static const auto kName = QRegularExpression(u"^([0-9A-F]{16})[s01]$"_q);
	auto result = base::flat_set<QString>();
	for (const auto &file : QDir(_folder).entryList(QDir::Files)) {
		const auto match = kName.match(file);
		if (match.hasMatch() && !known.contains(match.captured(1))) {
			result.emplace(match.captured(1));
		}
	}
	return int(result.size());
}

std::vector<QString> ArchiveFiles::listLater() const {
	static const auto kName = QRegularExpression(u"^(later[0-9]+)[s01]$"_q);
	auto result = base::flat_set<QString>();
	for (const auto &file : QDir(_folder).entryList(QDir::Files)) {
		if (const auto match = kName.match(file); match.hasMatch()) {
			result.emplace(match.captured(1));
		}
	}
	return { begin(result), end(result) };
}

QString ArchiveFiles::nameLater() const {
	for (auto i = 1;; ++i) {
		const auto result = u"later"_q + QString::number(i);
		if (FindFile(_folder + result).isEmpty()) {
			return result;
		}
	}
}

} // namespace TGHub::MessageHistory
