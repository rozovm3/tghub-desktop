/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "tghub/tghub_sync_network.h"
#include "tghub/tghub_sync_rows.h"

#include <QtCore/QThread>

#include <deque>
#include <functional>
#include <map>
#include <memory>

// Drives one engine of tghub-sync-core, for one account, on a thread of its
// own: events, then saving, then tasks. Knows nothing of the application, so
// that tests can run two of them against a real server.
namespace TGHub::Sync {

// What the engine answers to a command: TGSYNC_OK and the others.
using Result = int;

struct HostStatus {
	enum class State {
		Starting,
		Syncing,
		Synced,
		Offline,
		Stopped, // See EventStopped.
		Damaged, // The rows can't be read: connect anew.
		Failed, // Can't save or start now, will be tried again.
	};
	State state = State::Starting;
	uint32 queued = 0;

	friend inline bool operator==(
		const HostStatus&,
		const HostStatus&) = default;
};

// Values of the client itself, in the same file as the rows of the engine.
using ClientValues = std::map<QByteArray, QByteArray>;

// Among them, written by the host: the address of the server, its key, and
// why the engine has stopped (encoded Stop), while it has.
inline constexpr auto kAddressValue = "address";
inline constexpr auto kServerValue = "server";
inline constexpr auto kStopValue = "stop";

// A file that is coming, encrypted as the rows are.
class PartFile final {
public:
	PartFile(
		const QString &folder,
		const Storage::EncryptionKey &key,
		const Id &blob);
	~PartFile();

	[[nodiscard]] static QString Path(const QString &folder, const Id &blob);

	[[nodiscard]] bool write(uint64 offset, const QByteArray &data);
	[[nodiscard]] std::optional<QByteArray> read(uint64 offset, int length);
	[[nodiscard]] bool flush();

private:
	[[nodiscard]] bool open(bool create);

	const QString _path;
	const Storage::EncryptionKey &_key;
	std::unique_ptr<QFile> _file;
	std::optional<Storage::CtrState> _state;

};

// All of them are called on the thread of the host. "done" may be called on
// any thread, once.
struct HostDelegate {
	std::function<void(const ClientValues&)> opened;

	// Nothing else happens until all is applied and saved (true). False: it
	// could not be, the engine will tell the same again.
	std::function<void(
		std::vector<Event>,
		std::function<void(bool)> done)> events;

	// Exactly part.length bytes of a file to be uploaded.
	std::function<void(
		ReadPart part,
		std::function<void(std::optional<QByteArray>)> done)> read;

	std::function<void(const HostStatus&)> status;
};

struct HostConfig {
	QString folder;
	Storage::EncryptionKey key;
	uint64 user = 0;
	std::function<uint64()> now; // Telegram's time in milliseconds.
	Route route;

	// To begin: what the link says. Later it is read from the rows.
	struct Server {
		Hash key = {};
		QString address;
	};
	std::optional<Server> server;
};

class Host final {
public:
	Host(HostConfig &&config, HostDelegate &&delegate);
	~Host();

	[[nodiscard]] static bool Exist(const QString &folder);

	// Rows, keys and files that were coming. No host may be running.
	static void Erase(const QString &folder);

	// With "flush" it is on the disk before "done": the application forgets
	// then that it has to be passed.
	void call(
		Command command,
		std::function<void(Result)> done = nullptr,
		bool flush = false);

	// Kept as they are said last also when the engine is opened anew.
	void listen(bool active);
	void uploads(bool allowed);

	void setRoute(const Route &route);

	// Kept until it can be saved.
	void setValue(
		const QByteArray &key,
		std::optional<QByteArray> value,
		bool secret = false);

private:
	class Worker;
	struct Gate;

	template <typename Callback>
	void post(Callback &&callback);

	QThread _thread;
	std::unique_ptr<Worker> _worker;

};

} // namespace TGHub::Sync
