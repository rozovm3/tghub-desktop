/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "storage/details/storage_file_utilities.h"
#include "tests/test_named_checks.hpp"
#include "tghub/tghub_archive_files.h"

#include <QtCore/QDir>
#include <QtCore/QTemporaryDir>

#include <windows.h>

#define CHECK_THAT(...) \
	do { \
		if (!(__VA_ARGS__)) { \
			return QString(u"line %1: "_q).arg(__LINE__) \
				+ QString::fromLatin1(#__VA_ARGS__); \
		} \
	} while (false)

namespace crl {

// Asked for by lib_ui, never used here.
rpl::producer<> on_main_update_requests() {
	return rpl::never<>();
}

} // namespace crl

namespace Logs {

bool DebugEnabled() {
	return false;
}

bool started() {
	return true;
}

void writeMain(const QString &v) {
}

void writeDebug(const QString &v) {
}

void writeMtp(int32 dc, const QString &v) {
}

} // namespace Logs

namespace Platform::ThirdParty {

void start() {
}

} // namespace Platform::ThirdParty

namespace TGHub::MessageHistory {
namespace {

using namespace Storage::details;
using Result = ArchiveFiles::Result;

constexpr auto kNewest = quint32(4);
constexpr auto kCount = 200;
constexpr auto kBad = 120;

const auto kIndex = u"index"_q;
const auto kChat = u"0123456789ABCDEF"_q;

// As in the index: the chat, its file and kind. As in the file of a chat: an
// id and a text.
struct Row {
	quint64 id = 0;
	quint64 file = 0;
	QString text;

	friend inline bool operator==(const Row&, const Row&) = default;
};
using Rows = std::vector<Row>;

[[nodiscard]] Rows Some(bool index, int count = kCount) {
	auto result = Rows();
	for (auto i = 1; i <= count; ++i) {
		result.push_back(index
			? Row{ .id = quint64(i), .file = quint64(i) * 7919 }
			: Row{
				.id = quint64(i),
				.text = u"message %1"_q.arg(i).repeated(i % 5 + 1),
			});
	}
	return result;
}

struct Files {
	Files() : folder(temporary.path() + '/') {
		auto data = MTP::AuthKey::Data();
		for (auto i = 0; i != int(data.size()); ++i) {
			data[i] = gsl::byte(i * 31 + 5);
		}
		key = std::make_shared<MTP::AuthKey>(data);
		archive.emplace(folder, key);
	}

	[[nodiscard]] Result read(const QString &name) {
		rows.clear();
		return archive->read(name, kNewest, [&](
				QDataStream &stream,
				quint32 version) {
			auto count = quint32();
			stream >> count;
			for (auto i = quint32(); i != count; ++i) {
				auto row = Row();
				stream >> row.id;
				if (name == kIndex) {
					auto kind = qint32();
					stream >> row.file >> kind;
				} else {
					auto text = QByteArray();
					stream >> text;
					row.text = QString::fromUtf8(text);
				}
				if (stream.status() != QDataStream::Ok) {
					return false;
				}
				rows.push_back(row);
			}
			return true;
		});
	}

	[[nodiscard]] bool write(
			const QString &name,
			const Rows &rows,
			quint32 version = kNewest,
			int bad = 0) {
		auto data = EncryptedDescriptor(16);
		data.stream << version << quint32(rows.size());
		for (const auto &row : rows) {
			data.stream << row.id;
			if (name == kIndex) {
				data.stream << row.file << qint32(1);
			} else if (int(row.id) == bad) {
				data.stream << quint32(0x7FFFFFF0); // The size of the text.
			} else {
				data.stream << row.text.toUtf8();
			}
			if (name == kIndex && int(row.id) == bad) {
				break;
			}
		}
		return archive->write(name, data, true);
	}

	[[nodiscard]] QByteArray bytes(const QString &file) const {
		auto result = QFile(folder + file);
		return result.open(QIODevice::ReadOnly)
			? result.readAll()
			: QByteArray();
	}

	void put(const QString &file, const QByteArray &bytes) const {
		auto to = QFile(folder + file);
		if (to.open(QIODevice::WriteOnly)) {
			to.write(bytes);
		}
	}

	[[nodiscard]] QStringList list() const {
		return QDir(folder).entryList(QDir::Files, QDir::Name);
	}

	QTemporaryDir temporary;
	QString folder;
	MTP::AuthKeyPtr key;
	std::optional<ArchiveFiles> archive;
	Rows rows;
};

class Lock final {
public:
	Lock(const QString &path, DWORD share)
	: _handle(CreateFileW(
		reinterpret_cast<const wchar_t*>(path.utf16()),
		GENERIC_READ,
		share,
		nullptr,
		OPEN_EXISTING,
		0,
		nullptr)) {
	}
	~Lock() {
		CloseHandle(_handle);
	}

	[[nodiscard]] bool good() const {
		return (_handle != INVALID_HANDLE_VALUE);
	}

private:
	const HANDLE _handle;

};

[[nodiscard]] QString Usual(const QString &name) {
	auto files = Files();
	const auto some = Some(name == kIndex);
	CHECK_THAT(files.read(name) == Result::Missing);
	CHECK_THAT(files.write(name, some));
	CHECK_THAT(files.read(name) == Result::Good && files.rows == some);

	// Exactly as the application itself reads it.
	auto descriptor = FileReadDescriptor();
	CHECK_THAT(ReadEncryptedFile(descriptor, name, files.folder, files.key));
	auto version = quint32();
	descriptor.stream >> version;
	CHECK_THAT(version == kNewest);

	CHECK_THAT(files.archive->clear(name) && files.list().isEmpty());
	CHECK_THAT(files.read(name) == Result::Missing);
	return QString();
}

[[nodiscard]] QString Locked(const QString &name) {
	auto files = Files();
	const auto some = Some(name == kIndex);
	CHECK_THAT(files.write(name, some));
	const auto file = name + 's';
	const auto was = files.bytes(file);
	{
		const auto lock = Lock(files.folder + file, 0);
		CHECK_THAT(lock.good());
		CHECK_THAT(files.read(name) == Result::Unread);
		CHECK_THAT(!files.archive->newer(name));
		CHECK_THAT(!files.write(name, Some(name == kIndex, 1)));
		CHECK_THAT(!files.archive->clear(name));
		CHECK_THAT(files.read(name) == Result::Unread);
	}
	// Also when it could be written by now: it wasn't read yet.
	CHECK_THAT(!files.write(name, Some(name == kIndex, 1)));
	CHECK_THAT(!files.archive->clear(name));
	CHECK_THAT(files.list() == QStringList(file) && files.bytes(file) == was);

	CHECK_THAT(files.read(name) == Result::Good && files.rows == some);
	CHECK_THAT(files.write(name, Some(name == kIndex, 1)));
	CHECK_THAT(files.read(name) == Result::Good && files.rows.size() == 1);
	return QString();
}

// The beginning is used, the whole file stays under another name.
[[nodiscard]] QString Damaged(
		const QString &name,
		Fn<QByteArray(QByteArray)> damage,
		int from,
		int till) {
	auto files = Files();
	const auto some = Some(name == kIndex);
	CHECK_THAT(files.write(name, some));
	const auto file = name + 's';
	const auto was = damage(files.bytes(file));
	files.put(file, was);

	CHECK_THAT(files.read(name) == Result::Damaged);
	const auto count = int(files.rows.size());
	CHECK_THAT(count >= from && count <= till);
	for (auto i = 0; i != count; ++i) {
		CHECK_THAT(files.rows[i] == some[i]);
	}
	const auto aside = file + u".damaged1"_q;
	CHECK_THAT(files.list() == QStringList(aside));
	CHECK_THAT(files.bytes(aside) == was);

	// A second one doesn't take the place of the first.
	CHECK_THAT(files.write(name, files.rows));
	const auto again = files.bytes(file).chopped(1);
	files.put(file, again);
	CHECK_THAT(files.read(name) == Result::Damaged);
	CHECK_THAT(files.bytes(aside) == was);
	CHECK_THAT(files.bytes(file + u".damaged2"_q) == again);
	return QString();
}

[[nodiscard]] QString CutOff(const QString &name) {
	const auto chop = [](double part) {
		return [=](QByteArray bytes) {
			return bytes.left(int(bytes.size() * part));
		};
	};
	return Test::NamedChecks::FirstFailure({
		Damaged(name, chop(0.5), 80, 120),
		Damaged(name, chop(0.95), 170, 199),
		Damaged(name, [](QByteArray bytes) { return bytes.left(30); }, 0, 0),
		Damaged(name, [](QByteArray bytes) { return bytes.left(5); }, 0, 0),
		Damaged(name, [](QByteArray) { return QByteArray(); }, 0, 0),
		Damaged(name, [](QByteArray bytes) {
			return QByteArray(bytes.size(), char(0));
		}, 0, 0),
	});
}

[[nodiscard]] QString Changed(const QString &name) {
	// Of the index all rows are read: garbage isn't told from numbers there.
	const auto index = (name == kIndex);
	auto files = Files();
	const auto some = Some(index);
	CHECK_THAT(files.write(name, some));
	const auto file = name + 's';
	auto bytes = files.bytes(file);
	const auto middle = int(bytes.size() / 2);
	bytes[middle] = char(bytes[middle] ^ 0x40);
	files.put(file, bytes);
	CHECK_THAT(files.read(name) == Result::Damaged);
	CHECK_THAT(files.rows.size() >= 80);
	for (auto i = 0; i != 80; ++i) {
		CHECK_THAT(files.rows[i] == some[i]);
	}
	CHECK_THAT(files.bytes(file + u".damaged1"_q) == bytes);
	return QString();
}

[[nodiscard]] QString BadRecord(const QString &name) {
	auto files = Files();
	const auto some = Some(name == kIndex);
	CHECK_THAT(files.write(name, some, kNewest, kBad));
	const auto file = name + 's';
	const auto was = files.bytes(file);
	CHECK_THAT(files.read(name) == Result::Damaged);
	const auto good = (name == kIndex) ? kBad : (kBad - 1);
	CHECK_THAT(files.rows == Rows(begin(some), begin(some) + good));
	CHECK_THAT(files.bytes(file + u".damaged1"_q) == was);
	CHECK_THAT(files.write(name, files.rows));
	CHECK_THAT(files.read(name) == Result::Good);
	CHECK_THAT(int(files.rows.size()) == good);
	return QString();
}

[[nodiscard]] QString BadAndLocked(const QString &name) {
	auto files = Files();
	CHECK_THAT(files.write(name, Some(name == kIndex), kNewest, kBad));
	const auto file = name + 's';
	const auto was = files.bytes(file);
	{
		// It can be read, but not renamed.
		const auto lock = Lock(files.folder + file, FILE_SHARE_READ);
		CHECK_THAT(lock.good());
		CHECK_THAT(files.read(name) == Result::Unread);
		CHECK_THAT(!files.write(name, Some(name == kIndex, 1)));
		CHECK_THAT(!files.archive->clear(name));
	}
	CHECK_THAT(files.list() == QStringList(file) && files.bytes(file) == was);
	CHECK_THAT(files.read(name) == Result::Damaged);
	CHECK_THAT(files.bytes(file + u".damaged1"_q) == was);
	return QString();
}

[[nodiscard]] QString Newer(const QString &name) {
	auto files = Files();
	const auto some = Some(name == kIndex);
	CHECK_THAT(files.write(name, some, kNewest + 1));
	const auto file = name + 's';
	const auto was = files.bytes(file);
	CHECK_THAT(files.read(name) == Result::Unread);
	CHECK_THAT(files.archive->newer(name));
	CHECK_THAT(!files.write(name, some) && !files.archive->clear(name));
	CHECK_THAT(files.list() == QStringList(file) && files.bytes(file) == was);

	// Older ones are read.
	auto old = Files();
	CHECK_THAT(old.write(name, some, 1));
	CHECK_THAT(old.read(name) == Result::Good && old.rows == some);
	return QString();
}

template <auto Check>
[[nodiscard]] QString Both() {
	return Test::NamedChecks::FirstFailure({ Check(kIndex), Check(kChat) });
}

[[nodiscard]] QString Names() {
	auto files = Files();
	const auto &archive = *files.archive;
	CHECK_THAT(archive.listLater().empty());
	CHECK_THAT(archive.nameLater() == u"later1"_q);
	CHECK_THAT(files.write(u"later1"_q, Some(false)));
	CHECK_THAT(files.write(u"later3"_q, Some(false)));
	CHECK_THAT(archive.nameLater() == u"later2"_q);
	CHECK_THAT(archive.listLater()
		== std::vector<QString>{ u"later1"_q, u"later3"_q });

	// A damaged one isn't read again.
	files.put(u"later3s"_q, "bad");
	CHECK_THAT(files.read(u"later3"_q) == Result::Damaged);
	CHECK_THAT(archive.listLater() == std::vector<QString>{ u"later1"_q });

	const auto other = u"FEDCBA9876543210"_q;
	CHECK_THAT(files.write(kIndex, Some(true)));
	CHECK_THAT(files.write(kChat, Some(false)));
	CHECK_THAT(files.write(other, Some(false)));
	CHECK_THAT(archive.countUnknown({ kChat, other }) == 0);
	CHECK_THAT(archive.countUnknown({ kChat }) == 1);
	CHECK_THAT(archive.countUnknown({}) == 2);
	return QString();
}

struct FakeStored {
	int key = 0;
};

struct FakeRecord {
	std::vector<FakeStored> stored;
};

struct FakeChat {
	bool loaded = false;
	bool unread = false;
	base::flat_map<int, FakeRecord> records;
};

// One file kept for messages of several chats.
[[nodiscard]] QString SharedMedia() {
	const auto with = [](std::vector<FakeStored> stored) {
		auto result = base::flat_map<int, FakeRecord>();
		result.emplace(1, FakeRecord());
		result.emplace(2, FakeRecord{ std::move(stored) });
		return result;
	};
	auto chats = base::flat_map<int, FakeChat>();
	chats.emplace(1, FakeChat{ .loaded = true, .records = with({ { 5 } }) });
	chats.emplace(2, FakeChat());
	chats.emplace(3, FakeChat());
	auto loads = std::vector<int>();
	auto locked = true;
	const auto load = [&](int peer, FakeChat &chat) {
		loads.push_back(peer);
		chat.loaded = true;
		if (peer == 2) {
			chat.records = with({ { 6 }, { 7 } });
		} else {
			chat.unread = locked;
		}
	};
	// The third can't be read, so nothing goes.
	CHECK_THAT(!MayRemoveMedia(chats, load, 5));
	CHECK_THAT(!MayRemoveMedia(chats, load, 7));
	CHECK_THAT(!MayRemoveMedia(chats, load, 8));
	CHECK_THAT(loads == std::vector<int>{ 2, 3 });

	locked = false;
	chats[2] = chats[3] = FakeChat();
	loads.clear();
	CHECK_THAT(!MayRemoveMedia(chats, load, 7)); // Of a chat not loaded yet.
	CHECK_THAT(loads == std::vector<int>{ 2, 3 });
	CHECK_THAT(!MayRemoveMedia(chats, load, 5));
	CHECK_THAT(MayRemoveMedia(chats, load, 8));
	chats[2].records[2].stored.pop_back();
	CHECK_THAT(MayRemoveMedia(chats, load, 7));
	CHECK_THAT(!MayRemoveMedia(chats, load, 6));
	return QString();
}

} // namespace
} // namespace TGHub::MessageHistory

int main() {
	using namespace TGHub::MessageHistory;
	const auto result = Test::NamedChecks::Run({
		{ "read and written", Both<Usual> },
		{ "locked", Both<Locked> },
		{ "cut off", Both<CutOff> },
		{ "changed in the middle", Both<Changed> },
		{ "a bad record", Both<BadRecord> },
		{ "a bad record, can't be put aside", Both<BadAndLocked> },
		{ "a newer version", Both<Newer> },
		{ "names", Names },
		{ "media of several chats", SharedMedia },
	});
	Storage::details::Finish();
	return result;
}
