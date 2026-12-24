/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tests/test_tghub_sync.h"

#include "base/basic_types.h"
#include "base/variant.h"
#include "tghub/tghub_sync.h"
#include "tghub/tghub_sync_link.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QProcess>
#include <QtCore/QRandomGenerator>

#include <cstdio>
#include <map>
#include <mutex>
#include <set>

#ifdef Q_OS_WIN
#include <windows.h>
#endif // Q_OS_WIN

namespace {

using namespace TGHub::Sync;

constexpr auto kUser = uint64(1001);
constexpr auto kChannel = Peer{ PeerKind::Channel, 42 };

#define NEED(condition) \
	do { \
		if (!(condition)) { \
			std::printf("FAIL line %d: %s\n", __LINE__, #condition); \
			std::fflush(stdout); \
			return 1; \
		} \
	} while (false)

void Say(const char *what) {
	std::printf("PASS %s\n", what);
	std::fflush(stdout);
}

[[nodiscard]] uint32 Base() {
	static const auto result = uint32(
		QDateTime::currentSecsSinceEpoch() - 100'000);
	return result;
}

[[nodiscard]] Copy MakeCopy(uint32 id, const QString &text, uint32 date) {
	auto result = Copy{ .key = { kChannel, date, id } };
	result.captured = date + 1;
	result.flags = kFactDeleted;
	result.content.text.text = text;
	return result;
}

[[nodiscard]] Command RecordOf(Body body) {
	return CommandRecord{ { Scope::Main, std::move(body) } };
}

[[nodiscard]] Session SessionOf(const QString &name) {
	return { 0, 1'789'000'000, 1, u"test"_q, name };
}

[[nodiscard]] Storage::EncryptionKey TestKey() {
	return Storage::EncryptionKey(bytes::vector(
		std::size_t(Storage::EncryptionKey::kSize),
		bytes::type(1)));
}

// What an application would keep of what comes.
struct Store {
	std::map<MsgKey, Copy> copies;
	std::map<VersionKey, Version> versions;
	std::map<MsgKey, File> files;
	std::set<MsgKey> erased;
	std::vector<EraseMedia> media; // Erased.
	std::map<MsgKey, QByteArray> downloaded;
	std::vector<Setting> settings;
	std::optional<ShownCode> code;
	std::optional<Session> asks;
	std::optional<Hash> member;
	std::optional<Stop> stopped;
	std::vector<Device> devices;
	std::vector<Id> removed;
	std::vector<int> warnings;
	std::optional<HostStatus> status;
	std::optional<ClientValues> values;
	std::vector<File> uploaded;
	bool paired = false;
	int parts = 0;
	int results = 0;
	int failures = 0;
	int refuse = 0; // How many outputs can't be applied.
};

[[nodiscard]] VersionKey KeyOf(const Version &version) {
	auto result = VersionKey{ version.message, version.date };
	const auto hash = QCryptographicHash::hash(
		version.text.text.toUtf8(),
		QCryptographicHash::Sha256);
	std::copy(
		hash.begin(),
		hash.begin() + result.text.size(),
		reinterpret_cast<char*>(result.text.data()));
	return result;
}

class TestDevice final {
public:
	TestDevice(const QString &folder, std::optional<Link> link)
	: _folder(folder)
	, _link(link) {
		open();
	}

	void open() {
		auto config = HostConfig{
			.folder = _folder,
			.key = TestKey(),
			.user = kUser,
			.now = [] {
				return uint64(QDateTime::currentMSecsSinceEpoch());
			},
		};
		if (_link) {
			config.server = HostConfig::Server{
				_link->server,
				_link->address,
			};
		}
		_host = std::make_unique<Host>(std::move(config), HostDelegate{
			.opened = [=, this](const ClientValues &values) {
				const auto lock = std::unique_lock(_mutex);
				_store.values = values;
			},
			.events = [=, this](
					std::vector<Event> events,
					std::function<void(bool)> done) {
				done(apply(events));
			},
			.read = [=, this](
					ReadPart part,
					std::function<void(std::optional<QByteArray>)> done) {
				const auto lock = std::unique_lock(_mutex);
				done(file.mid(part.offset, part.length));
			},
			.status = [=, this](const HostStatus &status) {
				const auto lock = std::unique_lock(_mutex);
				_store.status = status;
			},
		});
	}
	// As if the application had died: nothing is finished or told.
	void die() {
		_host = nullptr;
	}
	void call(Command command) {
		_host->call(std::move(command), [=, this](Result result) {
			const auto lock = std::unique_lock(_mutex);
			++_store.results;
			if (result != TGSYNC_OK) {
				++_store.failures;
				_lastFailure = result;
			}
		});
	}
	void listen() {
		_host->listen(true);
		_host->uploads(true);
	}
	void value(const QByteArray &key, const QByteArray &value) {
		_host->setValue(key, value);
	}
	void refuse(int count) {
		const auto lock = std::unique_lock(_mutex);
		_store.refuse = count;
	}
	void forgetDownloaded() {
		const auto lock = std::unique_lock(_mutex);
		_store.downloaded.clear();
	}
	[[nodiscard]] Store store() {
		const auto lock = std::unique_lock(_mutex);
		return _store;
	}
	[[nodiscard]] int lastFailure() {
		const auto lock = std::unique_lock(_mutex);
		return _lastFailure;
	}
	[[nodiscard]] bool wait(
			const std::function<bool(const Store&)> &ready,
			int seconds = 60) {
		auto timer = QElapsedTimer();
		timer.start();
		while (true) {
			{
				const auto lock = std::unique_lock(_mutex);
				if (ready(_store)) {
					return true;
				}
			}
			if (timer.elapsed() > seconds * 1000) {
				const auto now = store();
				std::printf(
					"copies %d status %d queued %d failure %d warnings:",
					int(now.copies.size()),
					now.status ? int(now.status->state) : -1,
					now.status ? int(now.status->queued) : -1,
					lastFailure());
				for (const auto warning : now.warnings) {
					std::printf(" %d", warning);
				}
				std::printf(
					" stop %d\n",
					now.stopped ? int(now.stopped->index()) : -1);
				return false;
			}
			QThread::msleep(5);
		}
	}

	QByteArray file;

private:
	[[nodiscard]] bool apply(const std::vector<Event> &events) {
		const auto lock = std::unique_lock(_mutex);
		if (_store.refuse) {
			--_store.refuse;
			return false;
		}
		for (const auto &event : events) {
			v::match(event, [&](const EventMerged &merged) {
				put(merged.value.body);
			}, [&](const EventErased &erased) {
				if (const auto media = std::get_if<BodyEraseMedia>(
						&erased.value.body)) {
					_store.media.push_back(media->value);
				}
				if (const auto messages = std::get_if<BodyEraseMessages>(
						&erased.value.body)) {
					for (const auto &[date, id] : messages->value.ids) {
						_store.erased.insert(
							{ messages->value.peer, date, id });
					}
				}
			}, [&](const EventSetting &setting) {
				_store.settings.push_back(setting.value);
			}, [&](const EventCode &code) {
				_store.code = code.value;
			}, [&](const EventAsks &asks) {
				_store.asks = asks.value;
			}, [&](const EventMember &member) {
				_store.member = member.value;
			}, [&](const EventStopped &stopped) {
				_store.stopped = stopped.value;
			}, [&](const EventDevices &devices) {
				_store.devices = devices.value.devices;
			}, [&](const EventRemoved &removed) {
				_store.removed.push_back(removed.value.device);
			}, [&](const EventWarning &warning) {
				_store.warnings.push_back(int(warning.value.index()));
			}, [&](const EventPaired &) {
				_store.paired = true;
			}, [&](const EventUploaded &uploaded) {
				_store.uploaded.push_back(uploaded.value);
			}, [&](const EventDownloaded &downloaded) {
				const auto key = TestKey();
				const auto &value = downloaded.value;
				_store.downloaded[MessageOf(value.target)] = PartFile(
					_folder,
					key,
					value.blob).read(0, int(value.size)).value_or(
						QByteArray());
			}, [](const auto &) {});
		}
		return true;
	}
	void put(const Body &body) {
		v::match(body, [&](const BodyCopy &copy) {
			_store.copies[copy.value.key] = copy.value;
		}, [&](const BodyVersion &version) {
			_store.versions[KeyOf(version.value)] = version.value;
		}, [&](const BodyFile &file) {
			_store.files[MessageOf(file.value.target)] = file.value;
		}, [&](const BodyEraseMessages &erase) {
			for (const auto &[date, id] : erase.value.ids) {
				_store.erased.insert({ erase.value.peer, date, id });
			}
		}, [](const auto &) {});
	}

	const QString _folder;
	const std::optional<Link> _link;
	std::mutex _mutex;
	Store _store;
	int _lastFailure = 0;
	std::unique_ptr<Host> _host;

};

// Passes one record after another until it is killed.
[[nodiscard]] int Victim(const QString &folder, uint32 base, int count) {
	auto device = TestDevice(folder, std::nullopt);
	device.listen();
	for (auto i = 0; i != count; ++i) {
		device.call(RecordOf(BodyCopy{ MakeCopy(
			10'000 + i,
			u"victim %1"_q.arg(i),
			base + i) }));
		std::printf("%d\n", i);
		std::fflush(stdout);
		QThread::msleep(3);
	}
	QThread::sleep(60);
	return 0;
}

[[nodiscard]] bool Connect(TestDevice &from, TestDevice &to) {
	from.call(CommandInvite{ false });
	if (!from.wait([](const Store &store) { return !!store.code; })) {
		return false;
	}
	to.call(CommandJoin{ { from.store().code->code, SessionOf(u"B"_q) } });
	if (!from.wait([](const Store &store) { return !!store.asks; })
		|| from.store().asks->deviceModel != u"B"_q
		|| to.store().paired) {
		return false;
	}
	from.call(CommandApprove{ true });
	return to.wait([](const Store &store) { return store.paired; });
}

} // namespace

int TestWithServer(const QStringList &arguments) {
	if (arguments[0] == u"victim"_q) {
		return Victim(
			arguments[1],
			arguments[2].toUInt(),
			arguments[3].toInt());
	}
	const auto link = ParseLink(arguments[0]);
	NEED(link && link->invite);
	const auto root = QDir(arguments[1]).absolutePath() + '/';
	const auto folderA = root + u"a/"_q;
	const auto folderB = root + u"b/"_q;
	NEED(!Host::Exist(folderA) && !Host::Exist(folderB));

	{
		// Without a link there is nothing to begin with.
		auto none = TestDevice(folderA, std::nullopt);
		none.listen();
		NEED(none.wait([](const Store &store) {
			return store.status
				&& store.status->state == HostStatus::State::Damaged;
		}));
	}
	NEED(!QDir(folderA).exists());
	Say("without a link nothing is written");

	auto a = TestDevice(folderA, link);
	auto b = TestDevice(folderB, link);
	a.call(CommandCreate{ {
		link->invite,
		std::nullopt,
		SessionOf(u"A"_q) } });
	a.listen();
	NEED(a.wait([](const Store &store) {
		return store.member
			&& store.status
			&& store.status->state == HostStatus::State::Synced;
	}));
	Say("a space by an invitation");

	const auto base = Base();
	const auto first = MakeCopy(1, u"\u043F\u0435\u0440\u0432\u043E\u0435"_q, base);
	const auto second = MakeCopy(2, u"second"_q, base + 1);
	auto version = Version{ first.key, base, base + 5 };
	version.text.text = u"before"_q;
	a.call(RecordOf(BodyCopy{ first }));
	a.call(RecordOf(BodyCopy{ second }));
	a.call(RecordOf(BodyVersion{ version }));
	NEED(Connect(a, b));
	b.listen();
	NEED(b.wait([&](const Store &store) {
		return store.copies.size() == 2 && store.versions.size() == 1;
	}));
	{
		const auto store = b.store();
		NEED(store.copies.at(first.key) == first);
		NEED(store.copies.at(second.key) == second);
		NEED(store.versions.begin()->second == version);
	}
	NEED(a.store().copies.empty());
	Say("a device connected by a code has the copies and the version");

	const auto third = MakeCopy(3, u"from the second"_q, base + 2);
	b.refuse(2);
	b.call(RecordOf(BodyCopy{ third }));
	NEED(a.wait([&](const Store &store) {
		return store.copies.contains(third.key);
	}));
	const auto fourth = MakeCopy(4, u"not at once"_q, base + 3);
	a.refuse(1);
	b.call(RecordOf(BodyCopy{ fourth }));
	NEED(a.wait([&](const Store &store) {
		return store.copies.contains(fourth.key);
	}));
	Say("back, also when it could not be kept at first");

	a.call(CommandSet{ {
		KeySaving{ SavingKey::KeepGroups },
		ValueNumber{ 30 } } });
	NEED(b.wait([](const Store &store) {
		return ranges::contains(store.settings, Setting{
			KeySaving{ SavingKey::KeepGroups },
			ValueNumber{ 30 } });
	}));
	Say("a setting");

	auto random = QRandomGenerator(9);
	auto data = QByteArray(9'000'001, char(0));
	for (auto &byte : data) {
		byte = char(random.bounded(256));
	}
	const auto sha = QCryptographicHash::hash(
		data,
		QCryptographicHash::Sha256);
	auto upload = Upload{
		.target = TargetCopy{ first.key },
		.size = uint64(data.size()),
	};
	std::copy(
		sha.begin(),
		sha.end(),
		reinterpret_cast<char*>(upload.content.data()));
	a.file = data;
	a.call(CommandUpload{ upload });
	for (auto i = 0; i != 3; ++i) {
		QThread::msleep(150);
		a.die();
		a.open();
		a.listen();
	}
	NEED(b.wait([&](const Store &store) {
		return store.files.contains(first.key);
	}));
	b.call(CommandDownload{ { Scope::Main, b.store().files.at(first.key) } });
	for (auto i = 0; i != 3; ++i) {
		QThread::msleep(150);
		b.die();
		b.open();
		b.listen();
	}
	NEED(b.wait([&](const Store &store) {
		return store.downloaded.contains(first.key);
	}));
	NEED(b.store().downloaded.at(first.key) == data);
	NEED(b.wait([&](const Store &store) {
		return QDir(folderB + u"parts"_q).isEmpty();
	}, 5));
	Say("a file, though both were killed on the way");

	// What has come can be asked for once more: it couldn't be read.
	b.forgetDownloaded();
	b.call(
		CommandDownload{ { Scope::Main, b.store().files.at(first.key) } });
	NEED(b.wait([&](const Store &store) {
		return store.downloaded.contains(first.key);
	}));
	NEED(b.store().downloaded.at(first.key) == data);
	Say("the same file once more");

	// Nothing can be saved, then the application is closed.
	b.refuse(1);
	b.call(RecordOf(BodyEraseMessages{ {
		kChannel,
		{ second.key.within() } } }));
	b.die();
	NEED(!b.store().refuse);
	b.open();
	b.listen();
	NEED(a.wait([&](const Store &store) {
		return store.erased.contains(second.key);
	}));
	NEED(a.store().erased.size() == 1);
	Say("an erasure, though it could not be kept at first");

	// Of a message named by its id all media is meant, whatever the kinds.
	b.call(RecordOf(BodyEraseMedia{ {
		kChannel,
		{ first.key.within() },
		{ MediaKind::Photo } } }));
	NEED(a.wait([&](const Store &store) {
		return !store.media.empty();
	}));
	NEED(a.store().media.front().ids == std::vector{ first.key.within() });
	NEED(a.store().media.front().kinds.empty());
	Say("media erased");

#ifdef Q_OS_WIN
	// A file that can't be read now is not an empty one.
	b.die();
	const auto rows = QDir::toNativeSeparators(folderB + u"rows"_q);
	const auto locked = CreateFileW(
		reinterpret_cast<const wchar_t*>(rows.utf16()),
		GENERIC_READ,
		0,
		nullptr,
		OPEN_EXISTING,
		0,
		nullptr);
	NEED(locked != INVALID_HANDLE_VALUE);
	b.open();
	b.listen();
	NEED(b.wait([](const Store &store) {
		return store.status
			&& store.status->state == HostStatus::State::Failed;
	}));
	b.value("one", "1");
	b.value("two", "1");
	b.value("two", "2");
	CloseHandle(locked);
	NEED(b.wait([](const Store &store) {
		return store.status
			&& store.status->state == HostStatus::State::Synced;
	}));
	NEED(b.wait([](const Store &store) {
		return store.values
			&& store.values->contains("one")
			&& store.values->contains("two")
			&& store.values->at("one") == "1"
			&& store.values->at("two") == "2";
	}));

	// Closed before the rows could be read again.
	b.die();
	{
		const auto again = CreateFileW(
			reinterpret_cast<const wchar_t*>(rows.utf16()),
			GENERIC_READ,
			0,
			nullptr,
			OPEN_EXISTING,
			0,
			nullptr);
		NEED(again != INVALID_HANDLE_VALUE);
		b.open();
		NEED(b.wait([](const Store &store) {
			return store.status
				&& store.status->state == HostStatus::State::Failed;
		}));
		b.value("two", "3");
		CloseHandle(again);
		b.die();
	}
	b.open();
	b.listen();
	NEED(b.wait([](const Store &store) {
		return store.values
			&& store.values->contains("two")
			&& store.values->at("two") == "3";
	}));
	Say("rows that could not be read for a while");
#endif // Q_OS_WIN

	for (auto i = 0; i != 300; ++i) {
		const auto copy = BodyCopy{ MakeCopy(
			1000 + i,
			u"text %1"_q.arg(i),
			base + 10 + i) };
		a.call(RecordOf(copy));
		if (i % 40 == 20) {
			QThread::msleep(random.bounded(60));
			a.die();
			a.open();
			a.listen();
		}
	}
	for (auto i = 0; i != 300; ++i) {
		a.call(RecordOf(BodyCopy{ MakeCopy(
			1000 + i,
			u"text %1"_q.arg(i),
			base + 10 + i) }));
	}
	const auto count = [](const Store &store, uint32 from, uint32 till) {
		return int(ranges::count_if(store.copies, [&](const auto &pair) {
			return pair.first.id >= from && pair.first.id < till;
		}));
	};
	NEED(b.wait([&](const Store &store) {
		return count(store, 1000, 1300) == 300;
	}));
	NEED(!a.store().stopped && !b.store().stopped);
	Say("three hundred records of a host that is closed again and again");

	// A process that is killed for real.
	a.die();
	constexpr auto kVictim = 400;
	for (auto i = 0; i != 8; ++i) {
		auto process = QProcess();
		process.start(QCoreApplication::applicationFilePath(), {
			u"server"_q,
			u"victim"_q,
			folderA,
			QString::number(base + 1000),
			QString::number(kVictim) });
		NEED(process.waitForStarted());
		NEED(process.waitForReadyRead());
		QThread::msleep(200 + random.bounded(700));
		process.kill();
		NEED(process.waitForFinished());
	}
	a.open();
	a.listen();
	for (auto i = 0; i != kVictim; ++i) {
		a.call(RecordOf(BodyCopy{ MakeCopy(
			10'000 + i,
			u"victim %1"_q.arg(i),
			base + 1000 + i) }));
	}
	NEED(b.wait([&](const Store &store) {
		return count(store, 10'000, 10'000 + kVictim) == kVictim;
	}));
	NEED(!a.store().stopped && !b.store().stopped);
	NEED(a.store().warnings.empty() && b.store().warnings.empty());
	Say("a process killed eight times in the middle");

	const auto other = b.store().devices;
	NEED(other.size() == 2);
	b.call(CommandRevoke{ {
		ranges::find(other, false, &Device::current)->id } });
	NEED(b.wait([](const Store &store) { return store.failures > 0; }));
	NEED(b.lastFailure() == TGSYNC_TOO_YOUNG);
	b.call(CommandLeave());
	NEED(b.wait([](const Store &store) {
		return store.stopped && v::is<StopLeft>(*store.stopped);
	}));
	NEED(a.wait([](const Store &store) {
		return ranges::count(store.devices, true, &Device::connected) == 1;
	}));
	NEED(a.store().removed.empty());
	b.die();

	// The engine tells that only once.
	b.open();
	NEED(b.wait([](const Store &store) {
		return store.values && store.values->contains(kStopValue);
	}));
	const auto stop = Decode<Stop>(b.store().values->at(kStopValue));
	NEED(stop && v::is<StopLeft>(*stop));
	NEED(b.wait([](const Store &store) {
		return store.status
			&& store.status->state == HostStatus::State::Stopped;
	}));
	b.die();
	Host::Erase(folderB);
	NEED(!QDir(folderB).exists());
	NEED(a.wait([](const Store &store) {
		return store.status
			&& store.status->state == HostStatus::State::Synced;
	}));
	Say("a device that leaves");
	return 0;
}
