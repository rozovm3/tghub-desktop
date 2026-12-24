/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_host.h"

#include "tghub/tghub_sync.h"

#include "base/algorithm.h"
#include "base/variant.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QTimer>

#include <range/v3/algorithm/any_of.hpp>
#include <range/v3/algorithm/remove_if.hpp>
#include <range/v3/view/reverse.hpp>

#include <QtCore/QtEndian>

#include <mutex>

namespace TGHub::Sync {
namespace {

// Rows of the engine and of the client live in one table.
constexpr auto kEngineRow = 'e';
constexpr auto kClientRow = 'c';
constexpr auto kDownloadRow = 'd';
constexpr auto kKeptRow = 'q'; // A command that must not be lost.

const auto kServerKey = QByteArray(kServerValue);
const auto kAddressKey = QByteArray(kAddressValue);
const auto kStopKey = QByteArray(kStopValue);

constexpr auto kMaxTimer = uint64(60 * 60 * 1000);
constexpr auto kReopenFirst = 1000;
constexpr auto kReopenLast = 10 * 60 * 1000;

[[nodiscard]] QByteArray Row(char type, const QByteArray &key) {
	return QByteArray(1, type) + key;
}

[[nodiscard]] QByteArray BytesOf(const Id &blob) {
	return QByteArray(
		reinterpret_cast<const char*>(blob.data()),
		blob.size());
}

[[nodiscard]] QByteArray KeptRow(uint64 number) {
	auto key = QByteArray(8, char(0));
	qToBigEndian(quint64(number), key.data());
	return Row(kKeptRow, key);
}

// What the client can't find among its own data and pass once more. A copy,
// a version or a file it can.
[[nodiscard]] bool MustBeKept(const Command &command) {
	if (const auto record = std::get_if<CommandRecord>(&command)) {
		const auto &body = record->value.body;
		return !v::is<BodyCopy>(body)
			&& !v::is<BodyVersion>(body)
			&& !v::is<BodyFile>(body)
			&& !v::is<BodySeen>(body);
	}
	return v::is<CommandSet>(command) || v::is<CommandLeave>(command);
}

[[nodiscard]] QString PartsFolder(const QString &folder) {
	return folder + u"parts/"_q;
}

} // namespace

PartFile::PartFile(
	const QString &folder,
	const Storage::EncryptionKey &key,
	const Id &blob)
: _path(Path(folder, blob))
, _key(key) {
}

PartFile::~PartFile() = default;

QString PartFile::Path(const QString &folder, const Id &blob) {
	return PartsFolder(folder)
		+ QString::fromLatin1(BytesOf(blob).toHex());
}

bool PartFile::open(bool create) {
	if (_state) {
		return true;
	}
	auto salt = bytes::array<Storage::kSaltSize>();
	const auto data = reinterpret_cast<char*>(salt.data());
	const auto size = qint64(salt.size());
	auto file = std::make_unique<QFile>(_path);
	const auto exists = file->exists();
	if (!exists && !create) {
		return false;
	} else if (!exists
		&& !QDir().mkpath(QFileInfo(_path).absolutePath())) {
		return false;
	} else if (!file->open(QIODevice::ReadWrite)) {
		return false;
	} else if (file->read(data, size) != size) {
		if (!create
			|| !FillRandom(salt.data(), salt.size())
			|| !file->resize(0)
			|| !file->seek(0)
			|| file->write(data, size) != size) {
			return false;
		}
	}
	_file = std::move(file);
	_state = _key.prepareCtrState(salt);
	return true;
}

bool PartFile::write(uint64 offset, const QByteArray &data) {
	if (!open(true)) {
		return false;
	}
	constexpr auto kBlock = qint64(Storage::CtrState::kBlockSize);
	const auto skip = qint64(offset) % kBlock;
	auto padded = QByteArray(skip, char(0)) + data;
	padded.resize((padded.size() + kBlock - 1) / kBlock * kBlock, char(0));
	_state->encrypt(
		bytes::make_detached_span(padded),
		qint64(offset) - skip);
	return _file->seek(qint64(Storage::kSaltSize) + qint64(offset))
		&& (_file->write(padded.constData() + skip, data.size())
			== data.size());
}

std::optional<QByteArray> PartFile::read(uint64 offset, int length) {
	if (length < 0 || !open(false)) {
		return std::nullopt;
	}
	constexpr auto kBlock = qint64(Storage::CtrState::kBlockSize);
	const auto skip = qint64(offset) % kBlock;
	auto padded = QByteArray(
		(skip + length + kBlock - 1) / kBlock * kBlock,
		char(0));
	if (!_file->seek(qint64(Storage::kSaltSize) + qint64(offset))
		|| _file->read(padded.data() + skip, length) != length) {
		return std::nullopt;
	}
	_state->decrypt(
		bytes::make_detached_span(padded),
		qint64(offset) - skip);
	return padded.mid(skip, length);
}

bool PartFile::flush() {
	return !_file || FlushToDisk(*_file);
}

// Callbacks given to the application may outlive the worker.
struct Host::Gate {
	std::mutex mutex;
	Worker *worker = nullptr;

	template <typename Callback>
	void pass(Callback &&callback);
};

class Host::Worker final : public QObject {
public:
	Worker(HostConfig &&config, HostDelegate &&delegate);
	~Worker();

	void close();
	void start();
	void enqueue(
		Command &&command,
		std::function<void(Result)> &&done,
		bool flush = false);
	void listen(bool active);
	void uploads(bool allowed);
	void setRoute(const Route &route);
	void setValue(
		const QByteArray &key,
		std::optional<QByteArray> value,
		bool secret);

private:
	using State = HostStatus::State;

	struct Pending {
		Command command;
		std::function<void(Result)> done;
		uint64 kept = 0; // The number of its row.
		bool flush = false;
	};

	void setRow(RowChange &&change);
	[[nodiscard]] bool saveRows();
	void open();
	[[nodiscard]] bool keep(Pending &pending);
	[[nodiscard]] bool takeKept(std::map<uint64, Command> &&kept);
	void closeEngine();
	void reopenLater();
	void next();
	void perform(Pending &&pending);
	void eventsDone(int generation, bool applied);
	[[nodiscard]] bool finish();
	void startTask(const Task &task);
	void answer(
		int generation,
		uint64 task,
		std::optional<QByteArray> &&result);
	void handleFiles(std::vector<Event> &events);
	void moveTo(const QString &address);
	void forgetDownload(const Id &blob);
	[[nodiscard]] PartFile &part(const Id &blob);
	void updateStatus();
	void setStatus(State state);

	const HostConfig _config;
	const HostDelegate _delegate;
	const std::shared_ptr<Gate> _gate;

	std::unique_ptr<Network> _network;
	std::unique_ptr<Rows> _rows;
	std::unique_ptr<QTimer> _wake;
	std::unique_ptr<QTimer> _reopen;
	tgsync_engine *_engine = nullptr;

	// Answers to what an engine that has been closed had asked are dropped.
	int _generation = 0;
	int _reopenDelay = kReopenFirst;

	std::deque<Pending> _queue;
	uint64 _keptLast = 0;
	bool _busy = false;
	bool _unusable = false;
	Output _output; // While its events are being applied.
	std::function<void(Result)> _outputDone;
	std::vector<RowChange> _extra; // Of ours, to be saved with the output.
	bool _flush = false; // The output with all before it.
	std::map<QByteArray, RowChange> _unsaved; // See setRow().

	std::map<Id, std::unique_ptr<PartFile>> _parts;
	std::map<Id, Target> _downloads;
	std::vector<Id> _finished;

	std::optional<bool> _listen;
	std::optional<bool> _uploads;
	std::optional<HostConfig::Server> _server;
	QString _address;

	bool _synced = false;
	bool _offline = false;
	bool _stopped = false;
	std::optional<HostStatus> _status;
	uint32 _queued = 0;

};

Host::Worker::Worker(HostConfig &&config, HostDelegate &&delegate)
: _config(std::move(config))
, _delegate(std::move(delegate))
, _gate(std::make_shared<Gate>())
, _server(_config.server) {
	_gate->worker = this;
}

template <typename Callback>
void Host::Gate::pass(Callback &&callback) {
	const auto lock = std::lock_guard(mutex);
	if (const auto strong = worker) {
		QMetaObject::invokeMethod(strong, [
			strong,
			callback = std::forward<Callback>(callback)
		]() mutable {
			callback(strong);
		}, Qt::QueuedConnection);
	}
}

void Host::Worker::close() {
	const auto lock = std::lock_guard(_gate->mutex);
	_gate->worker = nullptr;
}

Host::Worker::~Worker() {
	if (!_rows && !_unsaved.empty() && Rows::Exist(_config.folder)) {
		_rows = std::make_unique<Rows>(_config.folder, _config.key);
		if (_rows->open() == Rows::Result::Success) {
			[[maybe_unused]] const auto last = saveRows();
		}
	}
	closeEngine();
}

void Host::Worker::start() {
	_network = std::make_unique<Network>();
	_network->setRoute(_config.route);
	_wake = std::make_unique<QTimer>();
	_wake->setSingleShot(true);
	connect(_wake.get(), &QTimer::timeout, this, [=] {
		enqueue(CommandTick(), nullptr);
	});
	_reopen = std::make_unique<QTimer>();
	_reopen->setSingleShot(true);
	connect(_reopen.get(), &QTimer::timeout, this, [=] { open(); });
	setStatus(State::Starting);
	open();
}

void Host::Worker::closeEngine() {
	++_generation;
	_busy = false;
	_output = Output();
	_extra.clear();
	_flush = false;

	// The next engine gives its tasks the same numbers.
	_queue.erase(ranges::remove_if(_queue, [](const Pending &pending) {
		return v::is<CommandAnswer>(pending.command);
	}), end(_queue));
	if (_wake) {
		_wake->stop();
	}
	if (_network) {
		_network->cancelAll();
	}
	_parts.clear();
	_finished.clear();
	_downloads.clear();
	if (const auto engine = std::exchange(_engine, nullptr)) {
		tgsync_close(engine);
	}
	_rows = nullptr;
	_synced = false;
	if (const auto done = base::take(_outputDone)) {
		done(TGSYNC_BROKEN);
	}
}

void Host::Worker::reopenLater() {
	closeEngine();
	setStatus(State::Failed);
	_reopen->start(_reopenDelay);
	_reopenDelay = std::min(_reopenDelay * 2, kReopenLast);
}

void Host::Worker::open() {
	closeEngine();
	if (tgsync_abi_version() != TGSYNC_ABI_VERSION) {
		// A wrong build says nothing about the rows: they stay as they are.
		_unusable = true;
		setStatus(State::Failed);
		return;
	}
	const auto fresh = !Rows::Exist(_config.folder);
	if (fresh && !_server) {
		_unusable = true;
		setStatus(State::Damaged);
		return;
	}
	const auto damaged = [&] {
		closeEngine();
		_unusable = true;
		setStatus(State::Damaged);
	};
	_rows = std::make_unique<Rows>(_config.folder, _config.key);
	switch (_rows->open()) {
	case Rows::Result::Damaged: return damaged();
	case Rows::Result::Failed: return reopenLater();
	case Rows::Result::Success: break;
	}
	if (fresh && !_rows->save({
		{ Row(kClientRow, kServerKey), QByteArray(
			reinterpret_cast<const char*>(_server->key.data()),
			_server->key.size()) },
		{ Row(kClientRow, kAddressKey), _server->address.toUtf8() },
	})) {
		return reopenLater();
	} else if (!saveRows()) {
		return reopenLater();
	}

	const auto serverRow = Row(kClientRow, kServerKey);
	const auto addressRow = Row(kClientRow, kAddressKey);
	const auto server = _rows->value(serverRow);
	const auto address = _rows->value(addressRow);
	if ((!server && _rows->has(serverRow))
		|| (!address && _rows->has(addressRow))) {
		return reopenLater();
	} else if (!server || server->size() != qsizetype(Hash().size()) || !address) {
		return damaged();
	}
	_address = QString::fromUtf8(*address);
	_network->setAddress(_address);
	_engine = tgsync_open(
		_config.user,
		reinterpret_cast<const uint8_t*>(server->constData()));

	auto values = ClientValues();
	auto kept = std::map<uint64, Command>();
	auto loaded = int32_t(TGSYNC_OK);
	const auto result = _rows->each([&](
			const QByteArray &key,
			const QByteArray &value) {
		const auto type = key.isEmpty() ? char(0) : key[0];
		if (type == kEngineRow) {
			if (loaded == TGSYNC_OK) {
				loaded = tgsync_load(
					_engine,
					reinterpret_cast<const uint8_t*>(key.constData()) + 1,
					key.size() - 1,
					reinterpret_cast<const uint8_t*>(value.constData()),
					value.size());
			}
		} else if (type == kClientRow) {
			values.emplace(key.mid(1), value);
		} else if (type == kDownloadRow) {
			if (const auto file = Decode<File>(value)) {
				_downloads.emplace(file->blob, file->target);
			}
		} else if (type == kKeptRow && key.size() == 9) {
			if (auto command = Decode<Command>(value)) {
				kept.emplace(
					qFromBigEndian<quint64>(key.constData() + 1),
					std::move(*command));
			}
		}
	});
	if (result == Rows::Result::Damaged || loaded == TGSYNC_DAMAGED) {
		return damaged();
	} else if (result == Rows::Result::Failed || loaded != TGSYNC_OK) {
		return reopenLater();
	}
	if (!takeKept(std::move(kept))) {
		return reopenLater();
	}
	_stopped = values.contains(kStopKey);
	_delegate.opened(values);
	if (_stopped) {
		updateStatus();
	}

	// Commands that wait since before stay in the queue behind these.
	const auto first = [&](Command &&command) {
		_queue.push_front({ std::move(command), nullptr });
	};
	if (_listen) {
		first(CommandListen{ *_listen });
	}
	if (_uploads) {
		first(CommandUploads{ *_uploads });
	}
	next();
}

bool Host::Worker::keep(Pending &pending) {
	if (pending.kept || !MustBeKept(pending.command)) {
		return true;
	}
	const auto number = _keptLast + 1;
	if (!_rows->save({ { KeptRow(number), Encode(pending.command) } })
		|| !_rows->flush()) {
		return false;
	}
	pending.kept = _keptLast = number;
	return true;
}

// In the order they were given, before everything else that waits.
bool Host::Worker::takeKept(std::map<uint64, Command> &&kept) {
	_queue.erase(ranges::remove_if(_queue, [](const Pending &pending) {
		return pending.kept != 0;
	}), end(_queue));
	if (!kept.empty()) {
		_keptLast = std::max(_keptLast, kept.rbegin()->first);
	}
	for (auto &pending : _queue) {
		if (!keep(pending)) {
			return false;
		}
	}
	for (auto &[number, command] : kept | ranges::views::reverse) {
		_queue.push_front({ std::move(command), nullptr, number });
	}
	return true;
}

void Host::Worker::enqueue(
		Command &&command,
		std::function<void(Result)> &&done,
		bool flush) {
	if (_unusable) {
		if (done) {
			done(TGSYNC_DAMAGED);
		}
		return;
	}
	auto pending = Pending{ std::move(command), std::move(done) };
	pending.flush = flush;
	const auto good = !_rows || keep(pending);
	_queue.push_back(std::move(pending));
	if (good) {
		next();
	} else {
		reopenLater();
	}
}

void Host::Worker::listen(bool active) {
	_listen = active;
	if (_engine) {
		enqueue(CommandListen{ active }, nullptr);
	}
}

void Host::Worker::uploads(bool allowed) {
	if (_uploads == allowed) {
		return;
	}
	_uploads = allowed;
	if (_engine) {
		enqueue(CommandUploads{ allowed }, nullptr);
	}
}

void Host::Worker::setRoute(const Route &route) {
	_network->setRoute(route);
	if (_engine && _listen) {
		enqueue(CommandListen{ *_listen }, nullptr);
	}
}

void Host::Worker::setValue(
		const QByteArray &key,
		std::optional<QByteArray> value,
		bool secret) {
	setRow({
		Row(kClientRow, key),
		std::move(value),
		secret ? RowClass::Secret : RowClass::Plain,
	});
}

void Host::Worker::setRow(RowChange &&change) {
	auto key = change.key;
	_unsaved.insert_or_assign(std::move(key), std::move(change));
	if (_rows && !saveRows()) {
		reopenLater();
	}
}

// The rows may be closed for a while, after a failure. What was to be saved
// meanwhile isn't told again.
bool Host::Worker::saveRows() {
	if (_unsaved.empty()) {
		return true;
	}
	auto changes = std::vector<RowChange>();
	for (const auto &[key, change] : _unsaved) {
		changes.push_back(change);
	}
	if (!_rows->save(changes)) {
		return false;
	}
	_unsaved.clear();
	return true;
}

void Host::Worker::next() {
	// A delegate or a callback may add commands, but nothing runs inside
	// of another call.
	while (_engine && !_busy && !_queue.empty()) {
		auto pending = std::move(_queue.front());
		_queue.pop_front();
		perform(std::move(pending));
	}
}

void Host::Worker::perform(Pending &&pending) {
	_busy = true;

	auto random = std::array<uint8_t, TGSYNC_RANDOM>();
	auto buffer = tgsync_buffer();
	const auto bytes = Encode(pending.command);
	const auto result = FillRandom(random.data(), random.size())
		? tgsync_call(
			_engine,
			_config.now(),
			random.data(),
			random.size(),
			reinterpret_cast<const uint8_t*>(bytes.constData()),
			bytes.size(),
			&buffer)
		: TGSYNC_BAD_RANDOM;
	auto output = std::optional<Output>();
	if (result == TGSYNC_OK) {
		output = Decode<Output>(QByteArray::fromRawData(
			reinterpret_cast<const char*>(buffer.data),
			qsizetype(buffer.size)));
	}
	tgsync_buffer_free(&buffer);

	if (result == TGSYNC_DAMAGED) {
		closeEngine();
		_unusable = true;
		setStatus(State::Damaged);
	} else if (result == TGSYNC_BROKEN || (result == TGSYNC_OK && !output)) {
		reopenLater();
	} else if (result == TGSYNC_OK) {
		if (const auto download = std::get_if<CommandDownload>(
				&pending.command)) {
			const auto &file = download->value.file;
			_downloads.emplace(file.blob, file.target);
			_extra.push_back({
				Row(kDownloadRow, BytesOf(file.blob)),
				Encode(file),
			});
		}
		_output = std::move(*output);
		_outputDone = std::move(pending.done);
		_flush = pending.flush;
		if (pending.kept) {
			_extra.push_back({ KeptRow(pending.kept), std::nullopt });
			if (_outputDone) {
				// If it fails, the command is taken from the rows again.
				_outputDone = [done = std::move(_outputDone)](Result result) {
					if (result == TGSYNC_OK) {
						done(result);
					}
				};
			}
		}
		if (_stopped
			&& (v::is<CommandResume>(pending.command)
				|| v::is<CommandRevoke>(pending.command)
				|| v::is<CommandLeave>(pending.command))) {
			_stopped = false;
			_extra.push_back({ Row(kClientRow, kStopKey), std::nullopt });
		}
		for (const auto &event : _output.events) {
			if (v::is<EventSynced>(event)) {
				_synced = true;
			} else if (const auto stop = std::get_if<EventStopped>(&event)) {
				_stopped = true;
				_extra.push_back({
					Row(kClientRow, kStopKey),
					Encode(stop->value),
				});
			} else if (const auto warning = std::get_if<EventWarning>(
					&event)) {
				if (const auto moved = std::get_if<WarningMoved>(
						&warning->value)) {
					moveTo(moved->value);
				}
			}
		}
		handleFiles(_output.events);
		const auto generation = _generation;
		if (_output.events.empty()) {
			[[maybe_unused]] const auto finished = finish();
		} else {
			_delegate.events(
				base::take(_output.events),
				[=, gate = _gate](bool applied) {
					gate->pass([=](Worker *worker) {
						worker->eventsDone(generation, applied);
					});
				});
		}
		return;
	}
	_busy = false;
	if (pending.kept && result == TGSYNC_BROKEN) {
		return; // It is taken from the rows again.
	} else if (pending.kept) {
		setRow({ KeptRow(pending.kept), std::nullopt });
	}
	if (pending.done) {
		pending.done(result);
	}
}

void Host::Worker::eventsDone(int generation, bool applied) {
	if (generation != _generation) {
		return;
	} else if (!applied) {
		if (const auto done = base::take(_outputDone)) {
			done(TGSYNC_BROKEN);
		}
		reopenLater();
		return;
	}
	if (finish()) {
		_reopenDelay = kReopenFirst;
	}
	next();
}

bool Host::Worker::finish() {
	auto output = base::take(_output);
	const auto done = base::take(_outputDone);

	for (auto &change : output.changes) {
		change.key = Row(kEngineRow, change.key);
	}
	for (auto &change : base::take(_extra)) {
		output.changes.push_back(std::move(change));
	}
	for (const auto &blob : _finished) {
		output.changes.push_back({
			Row(kDownloadRow, BytesOf(blob)),
			std::nullopt,
		});
	}
	const auto sends = ranges::any_of(output.tasks, [](const Task &task) {
		return v::is<ActionSend>(task.action);
	});
	const auto flush = base::take(_flush) || sends;
	const auto saved = [&] {
		for (const auto &[blob, part] : _parts) {
			if (!part->flush()) {
				return false;
			}
		}
		return _rows->save(output.changes) && (!flush || _rows->flush());
	}();
	if (!saved) {
		if (done) {
			done(TGSYNC_BROKEN);
		}
		reopenLater();
		return false;
	}
	for (const auto &blob : base::take(_finished)) {
		forgetDownload(blob);
	}

	for (const auto &task : output.tasks) {
		startTask(task);
		if (!_engine) {
			if (done) {
				done(TGSYNC_OK);
			}
			return false;
		}
	}
	if (output.wake) {
		const auto now = _config.now();
		const auto left = (*output.wake > now) ? (*output.wake - now) : 0;
		_wake->start(int(std::min(left, kMaxTimer)));
	} else {
		_wake->stop();
	}
	_queued = output.queued;
	updateStatus();

	_busy = false;
	if (done) {
		done(TGSYNC_OK);
	}
	return true;
}

void Host::Worker::startTask(const Task &task) {
	const auto id = task.id;
	const auto generation = _generation;
	if (task.replaces) {
		_network->cancel(*task.replaces);
	}
	v::match(task.action, [&](const ActionSend &send) {
		_network->send(
			id,
			send.value.body,
			int(send.value.timeout),
			[=](std::optional<QByteArray> result) {
				const auto offline = !result.has_value();
				if (generation == _generation && _offline != offline) {
					_offline = offline;
					updateStatus();
				}
				answer(generation, id, std::move(result));
			});
	}, [&](const ActionLoad &load) {
		auto values = std::vector<std::optional<QByteArray>>();
		for (const auto &key : load.value) {
			const auto row = Row(kEngineRow, key);
			values.push_back(_rows->value(row));
			if (!values.back() && _rows->has(row)) {
				reopenLater(); // Can't be read now, but it is there.
				return;
			}
		}
		answer(generation, id, Encode(values));
	}, [&](const ActionRead &read) {
		if (read.value.upload) {
			_delegate.read(read.value, [=, gate = _gate](
					std::optional<QByteArray> result) {
				gate->pass([=](Worker *worker) mutable {
					worker->answer(generation, id, std::move(result));
				});
			});
		} else {
			answer(generation, id, part(read.value.blob).read(
				read.value.offset,
				int(read.value.length)));
		}
	});
}

void Host::Worker::answer(
		int generation,
		uint64 task,
		std::optional<QByteArray> &&result) {
	if (generation != _generation) {
		return;
	}
	// Not at once: the output that brought the task may still be handled.
	_queue.push_back({ CommandAnswer{ { task, std::move(result) } } });
	QMetaObject::invokeMethod(this, [=] {
		next();
	}, Qt::QueuedConnection);
}

PartFile &Host::Worker::part(const Id &blob) {
	auto &result = _parts[blob];
	if (!result) {
		result = std::make_unique<PartFile>(
			_config.folder,
			_config.key,
			blob);
	}
	return *result;
}

void Host::Worker::handleFiles(std::vector<Event> &events) {
	auto failed = std::vector<Id>();
	for (const auto &event : events) {
		if (const auto piece = std::get_if<EventPart>(&event)) {
			const auto &[blob, offset, data] = piece->value;
			if (!part(blob).write(offset, data)) {
				failed.push_back(blob);
			}
		} else if (const auto file = std::get_if<EventDownloaded>(&event)) {
			const auto i = _parts.find(file->value.blob);
			if (i != end(_parts)) {
				if (!i->second->flush()) {
					failed.push_back(file->value.blob);
				}
				_parts.erase(i);
			}
			_finished.push_back(file->value.blob);
		} else if (const auto fail = std::get_if<EventFileFailed>(&event)) {
			for (const auto &[blob, target] : _downloads) {
				if (target == fail->value.target) {
					_finished.push_back(blob);
				}
			}
		}
	}
	events.erase(ranges::remove_if(events, [](const Event &event) {
		return v::is<EventPart>(event);
	}), end(events));
	for (const auto &blob : failed) {
		const auto i = _downloads.find(blob);
		if (i != end(_downloads)) {
			events.push_back(EventFileFailed{
				{ i->second, FileFailure::Unreadable } });
			_queue.push_back({ CommandCancel{ i->second } });
		}
		_finished.push_back(blob);
	}
}

void Host::Worker::moveTo(const QString &address) {
	// The engine checks that it is the same server.
	if (MayMove(_address, address)) {
		_address = address;
		_network->setAddress(address);
		_extra.push_back({
			Row(kClientRow, kAddressKey),
			address.toUtf8(),
		});
	}
}

void Host::Worker::forgetDownload(const Id &blob) {
	_parts.erase(blob);
	_downloads.erase(blob);
	QFile::remove(PartFile::Path(_config.folder, blob));
}

void Host::Worker::updateStatus() {
	setStatus(_stopped
		? State::Stopped
		: _offline
		? State::Offline
		: (_synced && !_queued)
		? State::Synced
		: State::Syncing);
}

void Host::Worker::setStatus(State state) {
	const auto status = HostStatus{ state, _queued };
	if (_status != status) {
		_status = status;
		_delegate.status(status);
	}
}

Host::Host(HostConfig &&config, HostDelegate &&delegate)
: _worker(std::make_unique<Worker>(std::move(config), std::move(delegate))) {
	_thread.setObjectName("TGHub Sync");
	_worker->moveToThread(&_thread);
	_thread.start(QThread::LowPriority);
	post([](Worker *worker) { worker->start(); });
}

Host::~Host() {
	// Everything of the worker belongs to its thread.
	const auto worker = _worker.release();
	worker->close();
	QObject::connect(
		&_thread,
		&QThread::finished,
		worker,
		&QObject::deleteLater);
	// After what it has been given already.
	const auto thread = &_thread;
	QMetaObject::invokeMethod(worker, [=] {
		thread->quit();
	}, Qt::QueuedConnection);
	_thread.wait();
}

template <typename Callback>
void Host::post(Callback &&callback) {
	const auto worker = _worker.get();
	QMetaObject::invokeMethod(worker, [
		worker,
		callback = std::forward<Callback>(callback)
	]() mutable {
		callback(worker);
	}, Qt::QueuedConnection);
}

bool Host::Exist(const QString &folder) {
	return Rows::Exist(folder);
}

void Host::Erase(const QString &folder) {
	Rows::Erase(folder);
	QDir(folder).removeRecursively();
}

void Host::call(
		Command command,
		std::function<void(Result)> done,
		bool flush) {
	post([
		command = std::move(command),
		done = std::move(done),
		flush
	](Worker *worker) mutable {
		worker->enqueue(std::move(command), std::move(done), flush);
	});
}

void Host::listen(bool active) {
	post([=](Worker *worker) { worker->listen(active); });
}

void Host::uploads(bool allowed) {
	post([=](Worker *worker) { worker->uploads(allowed); });
}

void Host::setRoute(const Route &route) {
	post([=](Worker *worker) { worker->setRoute(route); });
}

void Host::setValue(
		const QByteArray &key,
		std::optional<QByteArray> value,
		bool secret) {
	post([=](Worker *worker) { worker->setValue(key, value, secret); });
}

} // namespace TGHub::Sync
