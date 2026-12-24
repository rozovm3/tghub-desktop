/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_rows.h"

#include "base/openssl_help.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QtEndian>

#include <openssl/rand.h>

#include <filesystem>

#ifdef Q_OS_WIN
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <io.h>
#else // Q_OS_WIN
#include <unistd.h>
#endif // Q_OS_WIN

namespace TGHub::Sync {
namespace {

constexpr auto kMagic = "TGHUBSR1";
constexpr auto kMagicSize = 8;
constexpr auto kHeaderSize = kMagicSize + int(Storage::kSaltSize);
constexpr auto kBlock = int(Storage::CtrState::kBlockSize);
constexpr auto kMacSize = int(openssl::kSha256Size);

// Longest piece of a transaction, unless one value is longer.
constexpr auto kPiece = 4 * 1024 * 1024;
constexpr auto kMaxPiece = 256 * 1024 * 1024;

constexpr auto kCompactFrom = 4 * 1024 * 1024;
constexpr auto kCompactSecretsTill = 1024 * 1024;

// size:4 last:1 (type:1 present:1 keySize:4 valueSize:4 key value)*
constexpr auto kPieceHead = 5;
constexpr auto kItemHead = 10;

[[nodiscard]] QString PathOf(const QString &folder) {
	return folder + u"rows"_q;
}

[[nodiscard]] QString NewPathOf(const QString &folder) {
	return folder + u"rows.new"_q;
}

[[nodiscard]] int Padded(int size) {
	return (size + kBlock - 1) / kBlock * kBlock;
}

[[nodiscard]] bytes::span Span(QByteArray &data) {
	return bytes::make_detached_span(data);
}

void Put(QByteArray &to, quint32 value) {
	const auto little = qToLittleEndian(value);
	to.append(reinterpret_cast<const char*>(&little), sizeof(little));
}

[[nodiscard]] quint32 Get(const char *from) {
	return qFromLittleEndian<quint32>(from);
}

[[nodiscard]] bool Replace(const QString &from, const QString &to) {
	auto error = std::error_code();
	std::filesystem::rename(
		std::filesystem::path(from.toStdWString()),
		std::filesystem::path(to.toStdWString()),
		error);
	return !error;
}

} // namespace

std::optional<QByteArray> WrapSecret(const QByteArray &value) {
#ifdef Q_OS_WIN
	auto in = DATA_BLOB{
		DWORD(value.size()),
		reinterpret_cast<BYTE*>(const_cast<char*>(value.constData())),
	};
	auto out = DATA_BLOB();
	if (!CryptProtectData(
			&in,
			nullptr,
			nullptr,
			nullptr,
			nullptr,
			CRYPTPROTECT_UI_FORBIDDEN,
			&out)) {
		return std::nullopt;
	}
	const auto result = QByteArray(
		reinterpret_cast<const char*>(out.pbData),
		out.cbData);
	LocalFree(out.pbData);
	return result;
#else // Q_OS_WIN
	return std::nullopt;
#endif // Q_OS_WIN
}

std::optional<QByteArray> UnwrapSecret(const QByteArray &value) {
#ifdef Q_OS_WIN
	auto in = DATA_BLOB{
		DWORD(value.size()),
		reinterpret_cast<BYTE*>(const_cast<char*>(value.constData())),
	};
	auto out = DATA_BLOB();
	if (!CryptUnprotectData(
			&in,
			nullptr,
			nullptr,
			nullptr,
			nullptr,
			CRYPTPROTECT_UI_FORBIDDEN,
			&out)) {
		return std::nullopt;
	}
	const auto result = QByteArray(
		reinterpret_cast<const char*>(out.pbData),
		out.cbData);
	SecureZeroMemory(out.pbData, out.cbData);
	LocalFree(out.pbData);
	return result;
#else // Q_OS_WIN
	return std::nullopt;
#endif // Q_OS_WIN
}

bool FillRandom(void *data, std::size_t size) {
#ifdef Q_OS_WIN
	return BCryptGenRandom(
		nullptr,
		static_cast<PUCHAR>(data),
		ULONG(size),
		BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
#else // Q_OS_WIN
	return RAND_priv_bytes(static_cast<unsigned char*>(data), int(size)) == 1;
#endif // Q_OS_WIN
}

bool FlushToDisk(QFile &file) {
	if (!file.flush()) {
		return false;
	}
#ifdef Q_OS_WIN
	return _commit(file.handle()) == 0;
#else // Q_OS_WIN
	return fsync(file.handle()) == 0;
#endif // Q_OS_WIN
}

Rows::Rows(const QString &folder, Storage::EncryptionKey key)
: _folder(folder)
, _key(std::move(key)) {
}

Rows::~Rows() = default;

bool Rows::Exist(const QString &folder) {
	return QFileInfo::exists(PathOf(folder));
}

void Rows::Erase(const QString &folder) {
	QFile::remove(NewPathOf(folder));
	QFile::remove(PathOf(folder));
}

void Rows::close() {
	_file = nullptr;
	_state = std::nullopt;
	_macKey.clear();
	_mac.clear();
	_end = 0;
	_places.clear();
	_live = 0;
	_hadSecrets = _dirty = false;
}

auto Rows::open() -> Result {
	close();

	// Left by an application that has died before it was complete.
	QFile::remove(NewPathOf(_folder));

	if (!Exist(_folder)) {
		return (QDir().mkpath(_folder) && compact())
			? Result::Success
			: Result::Failed;
	}
	_file = std::make_unique<QFile>(PathOf(_folder));
	if (!_file->open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
		close();
		return Result::Failed;
	}
	const auto result = readAll();
	if (result != Result::Success) {
		close();
		return result;
	}
	// Nothing may be written over a torn end with the same keystream.
	const auto torn = (kHeaderSize + _end != _file->size());
	if ((torn || _hadSecrets || needCompact()) && !compact()) {
		close();
		return Result::Failed;
	}
	return Result::Success;
}

bool Rows::create(QFile &file) {
	auto salt = bytes::array<Storage::kSaltSize>();
	if (!FillRandom(salt.data(), salt.size())
		|| file.write(kMagic, kMagicSize) != kMagicSize
		|| (file.write(
			reinterpret_cast<const char*>(salt.data()),
			salt.size()) != qint64(salt.size()))) {
		return false;
	}
	_state = _key.prepareCtrState(salt);
	_macKey = openssl::HmacSha256(_key.data(), salt);
	_mac = bytes::vector(kMacSize);
	_end = 0;
	return true;
}

auto Rows::readAll() -> Result {
	auto head = _file->read(kHeaderSize);
	if (_file->error() != QFileDevice::NoError) {
		return Result::Failed;
	} else if (head.size() != kHeaderSize
		|| !head.startsWith(QByteArray(kMagic, kMagicSize))) {
		return Result::Damaged;
	}
	const auto salt = Span(head).subspan(kMagicSize);
	_state = _key.prepareCtrState(salt);
	_macKey = openssl::HmacSha256(_key.data(), salt);
	_mac = bytes::vector(kMacSize);
	_end = 0;

	const auto total = _file->size() - kHeaderSize;
	auto position = qint64();
	auto mac = _mac;
	auto pending = std::map<QByteArray, Place>();
	while (total - position >= kBlock) {
		auto first = _file->read(kBlock);
		if (first.size() != kBlock) {
			return Result::Failed;
		}
		_state->decrypt(Span(first), position);
		const auto size = Get(first.constData());
		if (size < kPieceHead || size > quint32(kMaxPiece)) {
			break;
		}
		const auto padded = Padded(int(size));
		if (total - position < padded + kMacSize) {
			break;
		}
		auto rest = _file->read(padded - kBlock + kMacSize);
		if (rest.size() != padded - kBlock + kMacSize) {
			return Result::Failed;
		}
		_state->decrypt(Span(rest), position + kBlock);
		auto piece = first + rest;
		const auto body = Span(piece).subspan(0, padded);
		const auto good = openssl::HmacSha256(
			_macKey,
			bytes::concatenate(mac, body));
		if (bytes::compare(good, Span(piece).subspan(padded)) != 0) {
			break;
		}
		mac = good;

		const auto last = (piece[4] != 0);
		const auto data = piece.constData();
		for (auto at = kPieceHead; at != int(size);) {
			if (int(size) - at < kItemHead) {
				return Result::Damaged;
			}
			const auto type = RowClass(uint8(data[at]));
			const auto present = (data[at + 1] != 0);
			const auto keySize = Get(data + at + 2);
			const auto valueSize = Get(data + at + 6);
			at += kItemHead;
			if (!Known(type)
				|| quint64(keySize) + valueSize > quint64(size - at)) {
				return Result::Damaged;
			}
			auto key = QByteArray(data + at, keySize);
			at += keySize;
			pending[std::move(key)] = Place{
				.offset = present ? (position + at) : -1,
				.size = int(valueSize),
				.type = type,
			};
			at += valueSize;
		}
		position += padded + kMacSize;
		if (last) {
			apply(base::take(pending));
			_mac = mac;
			_end = position;
		}
	}
	// The very first transaction is on the disk before the file gets its
	// name, so without it this is not a torn end but another key or damage.
	return _end ? Result::Success : Result::Damaged;
}

void Rows::apply(std::map<QByteArray, Place> &&places) {
	for (auto &[key, place] : places) {
		const auto i = _places.find(key);
		if (i != end(_places)) {
			_live -= i->first.size() + i->second.size;
			_hadSecrets |= (i->second.type == RowClass::Secret);
			if (place.offset < 0) {
				_places.erase(i);
				continue;
			}
			i->second = place;
		} else if (place.offset < 0) {
			continue;
		} else {
			_places.emplace(key, place);
		}
		_live += key.size() + place.size;
	}
}

bool Rows::append(
		QFile &file,
		const std::vector<Item> &items,
		bool last,
		std::map<QByteArray, Place> &places) {
	auto piece = QByteArray();
	auto till = _end;
	auto mac = _mac;
	const auto write = [&](bool finish) {
		const auto size = int(piece.size());
		const auto little = qToLittleEndian(quint32(size));
		memcpy(piece.data(), &little, sizeof(little));
		piece[4] = char(finish ? 1 : 0);
		piece.resize(Padded(size), char(0));
		mac = openssl::HmacSha256(
			_macKey,
			bytes::concatenate(mac, Span(piece)));
		piece.append(
			reinterpret_cast<const char*>(mac.data()),
			mac.size());
		_state->encrypt(Span(piece), till);
		if (!file.seek(kHeaderSize + till)
			|| file.write(piece) != piece.size()) {
			return false;
		}
		till += piece.size();
		return true;
	};
	piece.resize(kPieceHead);
	for (const auto &item : items) {
		const auto valueSize = item.value ? item.value->size() : 0;
		const auto full = kItemHead + item.key.size() + valueSize;
		if (full > kMaxPiece - kPieceHead) {
			return false;
		} else if (piece.size() > kPieceHead
			&& piece.size() + full > kPiece) {
			if (!write(false)) {
				return false;
			}
			piece = QByteArray(kPieceHead, char(0));
		}
		piece.append(char(item.type));
		piece.append(char(item.value ? 1 : 0));
		Put(piece, quint32(item.key.size()));
		Put(piece, quint32(valueSize));
		piece.append(item.key);
		places[item.key] = Place{
			.offset = item.value ? (till + piece.size()) : -1,
			.size = int(valueSize),
			.type = item.type,
		};
		if (item.value) {
			piece.append(*item.value);
		}
	}
	if (!write(last)) {
		return false;
	}
	_end = till;
	_mac = mac;
	return true;
}

std::optional<QByteArray> Rows::read(const Place &place) {
	const auto skip = int(place.offset % kBlock);
	const auto from = place.offset - skip;
	const auto size = Padded(skip + place.size);
	if (!_file || !_file->seek(kHeaderSize + from)) {
		return std::nullopt;
	}
	auto data = _file->read(size);
	if (data.size() != size) {
		return std::nullopt;
	}
	_state->decrypt(Span(data), from);
	return data.mid(skip, place.size);
}

auto Rows::each(
		const std::function<void(
			const QByteArray&,
			const QByteArray&)> &callback) -> Result {
	for (const auto &[key, place] : _places) {
		if (place.type == RowClass::Lazy) {
			continue;
		}
		auto value = read(place);
		if (!value) {
			return Result::Failed;
		} else if (place.type == RowClass::Secret) {
			value = UnwrapSecret(*value);
			if (!value) {
				return Result::Failed;
			}
		}
		callback(key, *value);
	}
	return Result::Success;
}

std::optional<QByteArray> Rows::value(const QByteArray &key) {
	const auto i = _places.find(key);
	if (i == end(_places)) {
		return std::nullopt;
	}
	auto result = read(i->second);
	return (result && i->second.type == RowClass::Secret)
		? UnwrapSecret(*result)
		: result;
}

bool Rows::has(const QByteArray &key) const {
	return _places.contains(key);
}

bool Rows::save(const std::vector<RowChange> &changes) {
	if (!_file) {
		return false;
	} else if (changes.empty()) {
		return true;
	}
	auto items = std::vector<Item>();
	items.reserve(changes.size());
	for (const auto &change : changes) {
		auto value = change.value;
		if (value && change.type == RowClass::Secret) {
			value = WrapSecret(*value);
			if (!value) {
				return false;
			}
		}
		items.push_back({ change.key, std::move(value), change.type });
	}
	auto places = std::map<QByteArray, Place>();
	if (!append(*_file, items, true, places) || !_file->flush()) {
		// Bytes past the end may be there: only a new opening may go on.
		close();
		return false;
	}
	_dirty = true;
	apply(std::move(places));
	return !needCompact() || compact();
}

bool Rows::flush() {
	if (!_file) {
		return false;
	} else if (_dirty && !FlushToDisk(*_file)) {
		return false;
	}
	_dirty = false;
	return true;
}

qint64 Rows::fileSize() const {
	return _file ? _file->size() : 0;
}

bool Rows::needCompact() const {
	return (_hadSecrets && _end < kCompactSecretsTill)
		|| (_end > kCompactFrom && _end / 3 > _live);
}

bool Rows::compact() {
	const auto path = NewPathOf(_folder);
	auto file = std::make_unique<QFile>(path);
	if (!file->open(QIODevice::ReadWrite | QIODevice::Truncate)) {
		return false;
	}
	auto fresh = Rows(_folder, _key);
	auto items = std::vector<Item>();
	auto size = qint64();
	auto places = std::map<QByteArray, Place>();
	const auto write = [&](bool last) {
		return fresh.append(*file, base::take(items), last, places);
	};
	const auto fill = [&] {
		if (!fresh.create(*file)) {
			return false;
		}
		for (const auto &[key, place] : _places) {
			auto value = read(place);
			if (!value) {
				return false;
			}
			size += key.size() + value->size();
			items.push_back({ key, std::move(value), place.type });
			if (size >= kPiece) {
				size = 0;
				if (!write(false)) {
					return false;
				}
			}
		}
		return write(true) && FlushToDisk(*file);
	};
	if (!fill()) {
		file = nullptr;
		QFile::remove(path);
		return false;
	}
	// Windows renames only a file nobody holds open.
	file = nullptr;
	_file = nullptr;
	if (!Replace(path, PathOf(_folder))) {
		QFile::remove(path);
		close();
		return false;
	}
	_file = std::make_unique<QFile>(PathOf(_folder));
	if (!_file->open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
		close();
		return false;
	}
	_state = fresh._state;
	_macKey = std::move(fresh._macKey);
	_mac = std::move(fresh._mac);
	_end = fresh._end;
	_places.clear();
	_live = 0;
	apply(std::move(places));
	_hadSecrets = _dirty = false;
	return true;
}

} // namespace TGHub::Sync
