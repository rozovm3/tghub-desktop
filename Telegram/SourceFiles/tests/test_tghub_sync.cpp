/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
// The parts of TGHub Sync that need no application: the encoding, the rows,
// the network and, with a real server, two hosts of the engine.
//
//   test_tghub_sync
//   test_tghub_sync server <link> <folder>
//
// The server is tghub-sync-server on 127.0.0.1, the link is an invitation.
#include "base/basic_types.h"
#include "base/algorithm.h"
#include "base/variant.h"
#include "tests/test_tghub_checks.hpp"
#include "tests/test_tghub_sync.h"
#include "tghub/tghub_sync_link.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QRandomGenerator>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

namespace {

using namespace TGHub::Sync;

[[nodiscard]] QByteArray Hex(const char *value) {
	return QByteArray::fromHex(value);
}

[[nodiscard]] std::vector<Command> GuideCommands() {
	const auto peer = Peer{ PeerKind::Channel, 42 };
	auto erase = EraseMessages{ .peer = peer };
	erase.ids = { { 1'700'000'000, 7 }, { 1'700'000'000, 300 } };
	return {
		CommandTick(),
		CommandListen{ true },
		CommandAnswer{ { 1000, std::nullopt } },
		CommandAnswer{ { 1, QByteArray("\x01\x02", 2) } },
		CommandRecord{ { Scope::Main, BodyEraseMessages{ erase } } },
	};
}

[[nodiscard]] QString GuideExamples() {
	const auto expected = std::vector<QByteArray>{
		Hex("820080"),
		Hex("820201"),
		Hex("8201821903e8f6"),
		Hex("82018201420102"),
		Hex("821482008202838202182a82821a6553f10007"
			"821a6553f10019012cf6"),
	};
	const auto commands = GuideCommands();
	for (auto i = 0; i != int(commands.size()); ++i) {
		CHECK_THAT(Encode(commands[i]) == expected[i]);
		CHECK_THAT(Decode<Command>(expected[i]) == commands[i]);
	}
	return QString();
}

// The bytes are of the engine itself: the guide has no example of these.
[[nodiscard]] QString WhatIsTold() {
	const auto bytes = Hex("858d8205830082008200838202182a1a6553f10007825001010101010101"
		"010101010101010101500202020202020202020202020202020282058300"
		"82018200838202182a1a6553f10007808205830082038201008150010101"
		"01010101010101010101010101820b828203582009090909090909090909"
		"090909090909090909090909090909090909090909098186500101010101"
		"0101010101010101010101850005066170616d0701000182108203815002"
		"02020202020202020202020202020282008200820c818150010101010101"
		"01010101010101010101821828820e825001010101010101010101010101"
		"0101015002020202020202020202020202020202821828820f8150010101"
		"01010101010101010101010101821828821019012c821828821180821828"
		"821282500101010101010101010101010101010150020202020202020202"
		"020202020202028218288213500202020202020202020202020202020282"
		"182982078080800102");
	const auto key = MsgKey{
		{ PeerKind::Channel, 42 },
		1'700'000'000,
		7 };
	const auto one = [](uchar value) {
		auto result = Id();
		result.fill(value);
		return result;
	};
	auto head = Head{ .seq = 3 };
	head.hash.fill(9);
	const auto a = one(1);
	const auto b = one(2);
	const auto target = Target(TargetCopy{ key });
	const auto main = Scope::Main;
	auto expected = Output();
	expected.events = {
		EventGone{ { main, LostMessage{ target }, { a, b } } },
		EventGone{ { main, LostFile{ target } } },
		EventGone{ {
			main,
			LostSetting{ KeyGhost{ GhostKey::Read } },
			{ a } } },
		EventDevices{ { head, { {
			.id = a,
			.session = { 0, 5, 6, u"p"_q, u"m"_q },
			.joined = 7,
			.connected = true,
			.pending = true,
		} } } },
		EventRecovery{ { RecoveryChange::Void, { b } } },
		EventMerged{ { main, BodyBroken{ { { a } } } } },
		EventWarning{ WarningContradicts{ { a, b } } },
		EventWarning{ WarningLeftOut{ { a } } },
		EventWarning{ WarningUnsent{ 300 } },
		EventWarning{ WarningNotConnected() },
		EventWarning{ WarningAlsoRemoved{ { a, b } } },
		EventWarning{ WarningNothingSince{ b } },
		EventStopped{ StopDamaged() },
	};
	expected.wake = 1;
	expected.queued = 2;
	CHECK_THAT(Decode<Output>(bytes) == expected);
	CHECK_THAT(Encode(expected) == bytes);

	// Of the interface before this one.
	CHECK_THAT(!Decode<Gone>(Hex("82008201820080")));
	CHECK_THAT(!Decode<RecoveryChange>(Hex("04")));
	return QString();
}

[[nodiscard]] QString Numbers() {
	const auto cases = std::vector<std::pair<uint64, QByteArray>>{
		{ 0, Hex("00") },
		{ 23, Hex("17") },
		{ 24, Hex("1818") },
		{ 255, Hex("18ff") },
		{ 256, Hex("190100") },
		{ 65535, Hex("19ffff") },
		{ 65536, Hex("1a00010000") },
		{ 0xFFFFFFFFULL, Hex("1affffffff") },
		{ 0x100000000ULL, Hex("1b0000000100000000") },
		{ ~0ULL, Hex("1bffffffffffffffff") },
	};
	for (const auto &[number, bytes] : cases) {
		CHECK_THAT(Encode(number) == bytes);
		CHECK_THAT(Decode<uint64>(bytes) == number);
	}
	// Longer than need be, unfinished, indefinite, of another kind.
	for (const auto bad : { "1817", "1900ff", "1a0000ffff",
		"1b00000000ffffffff", "18", "19ff", "1f", "1c", "20", "40", "" }) {
		CHECK_THAT(!Decode<uint64>(Hex(bad)));
	}
	CHECK_THAT(!Decode<uint32>(Hex("1b0000000100000000")));
	CHECK_THAT(!Decode<bool>(Hex("02")));
	CHECK_THAT(!Decode<bool>(Hex("f5")));
	CHECK_THAT(!Decode<uint64>(Hex("0000")));
	CHECK_THAT(!Decode<QString>(Hex("61ff"))); // Not UTF-8.
	CHECK_THAT(!Decode<QString>(Hex("5a7fffffff")));
	CHECK_THAT(!Decode<std::vector<uint32>>(Hex("9b7fffffffffffffff")));
	CHECK_THAT(!Decode<std::vector<uint32>>(Hex("9f01ff")));
	CHECK_THAT(!Decode<EntityKind>(Hex("00")));
	CHECK_THAT(!Decode<EntityKind>(Hex("16")));
	CHECK_THAT(!Decode<Command>(Hex("820480")));
	CHECK_THAT(Decode<QString>(Encode(u"\u044F\U0001F600"_q))
		== u"\u044F\U0001F600"_q);
	CHECK_THAT(Decode<QString>(Hex("63efbbbf")) == QString(QChar(0xFEFF)));
	return QString();
}

[[nodiscard]] std::vector<Body> SampleBodies() {
	const auto peer = Peer{ PeerKind::User, 1234567890123ULL };
	const auto key = MsgKey{ peer, 1'700'000'000, 77 };
	auto text = Text{ u"Hello \U0001F600 text"_q };
	text.entities = {
		{ 0, 5, EntityKind::Bold },
		{ 6, 2, EntityKind::CustomEmoji, 5368324170671202286ULL },
		{ 9, 4, EntityKind::TextUrl, {}, u"https://example.com/"_q },
	};
	auto media = Media{ .kind = MediaKind::Video, .size = 123456789 };
	media.name = u"a.mp4"_q;
	media.durationMs = 12'345;
	media.preview = QByteArray("\x01\x02\x03", 3);
	auto copy = Copy{ .key = key, .captured = 1'700'000'100 };
	copy.flags = kFactDeleted | kFactOutgoing;
	copy.content.from = peer;
	copy.content.text = text;
	copy.content.media = media;
	copy.content.reply = Reply{ {}, 12, text };
	copy.content.forward = Forward{
		Peer{ PeerKind::Channel, 5 },
		u"Name"_q,
		1'600'000'000,
		9 };
	copy.content.reactions = {
		{ ReactionEmoji{ u"\u2764"_q }, 3 },
		{ ReactionCustom{ 5 }, 1 },
		{ ReactionStar{ true }, 100 },
	};
	const auto version = VersionKey{ key, 1'700'000'050, { 1, 2, 3 } };
	auto erase = EraseMessages{ peer, { key.within() }, 1'700'000'200 };
	return {
		BodyCopy{ copy },
		BodyVersion{ { key, 1'700'000'050, 1'700'000'060, text, media } },
		BodyEraseMessages{ erase },
		BodyEraseVersions{ { peer, { version } } },
		BodyEraseMedia{ { peer, { key.within() }, { MediaKind::Voice } } },
		BodyOwnClear{ { peer, key.within(), 1'700'000'300 } },
		BodySeen{ { peer, 5, key.within() } },
		BodyChange{ {
			KeyException{ { peer, ExceptionItem::Typing } },
			ValueNumber{ 1 },
			{ 5, 6 },
			{ { { 9 }, { 4, 4 } } } } },
		BodySnapshot(),
		BodyFile{ { TargetVersion{ version }, { 7 }, 5, { 8 } } },
		BodyEvict{ { { { 7 } } } },
		BodyReport{ { 5, 1, { { { 1 }, 2, { 3 } } }, { { {}, 5, 6 } } } },
		BodyBroken{ { { { 7 }, { 8 } } } },
	};
}

// What the reader accepts is what the writer would have written, so no
// change of a byte can pass unnoticed or crash.
[[nodiscard]] QString DamagedInput() {
	auto random = QRandomGenerator(20261223);
	for (const auto &body : SampleBodies()) {
		const auto good = Encode(body);
		CHECK_THAT(Decode<Body>(good) == body);
		for (auto size = 0; size != int(good.size()); ++size) {
			CHECK_THAT(!Decode<Body>(good.first(size)));
		}
		CHECK_THAT(!Decode<Body>(good + char(0)));
		for (auto i = 0; i != 20'000; ++i) {
			auto bad = good;
			for (auto j = random.bounded(3) + 1; j != 0; --j) {
				bad[random.bounded(int(bad.size()))]
					= char(random.bounded(256));
			}
			if (const auto read = Decode<Body>(bad)) {
				CHECK_THAT(Encode(*read) == bad);
			}
		}
	}
	for (auto i = 0; i != 200'000; ++i) {
		auto noise = QByteArray(random.bounded(64), char(0));
		for (auto &byte : noise) {
			byte = char(random.bounded(256));
		}
		if (const auto read = Decode<Output>(noise)) {
			CHECK_THAT(Encode(*read) == noise);
		}
	}
	return QString();
}

[[nodiscard]] Storage::EncryptionKey Key(char fill) {
	return Storage::EncryptionKey(bytes::vector(
		std::size_t(Storage::EncryptionKey::kSize),
		bytes::type(fill)));
}

using Table = std::map<QByteArray, QByteArray>;

[[nodiscard]] std::optional<Table> ReadTable(
		const QString &folder,
		char key = 1) {
	auto rows = Rows(folder, Key(key));
	auto result = Table();
	if (rows.open() != Rows::Result::Success
		|| rows.each([&](const QByteArray &key, const QByteArray &value) {
			result.emplace(key, value);
		}) != Rows::Result::Success) {
		return std::nullopt;
	}
	return result;
}

[[nodiscard]] QByteArray ReadFile(const QString &path) {
	auto file = QFile(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void WriteFile(const QString &path, const QByteArray &data) {
	auto file = QFile(path);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(data);
	}
}

[[nodiscard]] QString RowsKeep() {
	const auto temp = QTemporaryDir();
	const auto folder = temp.path() + u"/sync/"_q;
	CHECK_THAT(!Rows::Exist(folder));
	auto random = QRandomGenerator(7);
	auto expected = Table();
	for (auto round = 0; round != 12; ++round) {
		auto rows = Rows(folder, Key(1));
		CHECK_THAT(rows.open() == Rows::Result::Success);
		for (auto i = 0; i != 40; ++i) {
			auto changes = std::vector<RowChange>();
			for (auto j = random.bounded(1, 6); j != 0; --j) {
				const auto secret = !random.bounded(20);
				const auto key = QByteArray(secret ? "s" : "p")
					+ QByteArray::number(random.bounded(secret ? 4 : 60));
				auto change = RowChange{ key };
				change.type = secret ? RowClass::Secret : RowClass::Plain;
				if (random.bounded(4)) {
					change.value = QByteArray(
						random.bounded(secret ? 40 : 60'000),
						char(random.bounded(256)));
					expected[key] = *change.value;
				} else {
					expected.erase(key);
				}
				changes.push_back(change);
			}
			CHECK_THAT(rows.save(changes));
			const auto some = QByteArray("p")
				+ QByteArray::number(random.bounded(60));
			const auto found = expected.find(some);
			CHECK_THAT(rows.value(some) == ((found != end(expected))
				? std::make_optional(found->second)
				: std::nullopt));
		}
		CHECK_THAT(rows.flush());
		// Most is out of date and has been left out.
		CHECK_THAT(rows.fileSize() < 16 * 1024 * 1024);
		rows.close();
		CHECK_THAT(ReadTable(folder) == expected);
	}
	CHECK_THAT(!ReadTable(folder, 2));

	auto rows = Rows(folder, Key(1));
	CHECK_THAT(rows.open() == Rows::Result::Success);
	CHECK_THAT(rows.save({ { "lazy", QByteArray("x"), RowClass::Lazy } }));
	CHECK_THAT(rows.value("lazy") == QByteArray("x"));
	CHECK_THAT(rows.has("lazy") && !rows.has("none"));
	rows.close();
	CHECK_THAT(ReadTable(folder) == expected);
	Rows::Erase(folder);
	CHECK_THAT(!Rows::Exist(folder));
	return QString();
}

// Whatever is left of the last transactions, the rest is whole.
[[nodiscard]] QString RowsTorn() {
	const auto temp = QTemporaryDir();
	const auto folder = temp.path() + u"/sync/"_q;
	const auto path = folder + u"rows"_q;
	auto tables = std::vector<Table>{ {} };
	auto sizes = std::vector<qsizetype>();
	{
		auto rows = Rows(folder, Key(1));
		CHECK_THAT(rows.open() == Rows::Result::Success);
		sizes.push_back(rows.fileSize());
		for (auto i = 0; i != 5; ++i) {
			auto table = tables.back();
			const auto common = QByteArray::number(i);
			const auto own = "key" + common;
			table["common"] = common;
			table[own] = QByteArray(i * 13, 'x');
			CHECK_THAT(rows.save({
				{ "common", common },
				{ own, table[own] },
			}));
			tables.push_back(table);
			sizes.push_back(rows.fileSize());
		}
	}
	const auto whole = ReadFile(path);
	CHECK_THAT(whole.size() == sizes.back());
	CHECK_THAT(!whole.contains("common"));
	for (auto size = sizes.front(); size <= whole.size(); size += 5) {
		auto count = 0;
		while (count + 1 < int(sizes.size()) && sizes[count + 1] <= size) {
			++count;
		}
		// Cut off there, or followed by nonsense.
		for (const auto &tail : { QByteArray(), QByteArray(64, char(0)) }) {
			WriteFile(path, whole.first(size) + tail);
			CHECK_THAT(ReadTable(folder) == tables[count]);
			CHECK_THAT(ReadTable(folder) == tables[count]);
		}
	}
	for (auto size = 0; size < int(sizes.front()); size += 3) {
		WriteFile(path, whole.first(size));
		CHECK_THAT(!ReadTable(folder));
	}
	// A changed byte is never taken for data.
	for (auto at = 0; at < int(whole.size()); at += 3) {
		auto bad = whole;
		bad[at] = char(bad[at] ^ 0x10);
		WriteFile(path, bad);
		const auto read = ReadTable(folder);
		CHECK_THAT(!read || ranges::contains(tables, *read));
	}
	// What was being written anew does not count until it has the name.
	WriteFile(path, whole);
	WriteFile(folder + u"rows.new"_q, whole.first(90));
	CHECK_THAT(ReadTable(folder) == tables.back());
	CHECK_THAT(!QFile::exists(folder + u"rows.new"_q));
	return QString();
}

[[nodiscard]] QString Parts() {
	const auto temp = QTemporaryDir();
	const auto folder = temp.path() + u"/sync/"_q;
	const auto key = Key(3);
	const auto blob = Id{ 1, 2, 3 };
	auto random = QRandomGenerator(5);
	auto data = QByteArray(300'001, char(0));
	for (auto &byte : data) {
		byte = char(random.bounded(256));
	}
	for (auto at = 0; at < data.size();) {
		const auto size = std::min(
			int(data.size()) - at,
			random.bounded(1, 70'000));
		auto part = PartFile(folder, key, blob);
		CHECK_THAT(part.write(at, data.mid(at, size)));
		CHECK_THAT(part.flush());
		at += size;
	}
	auto part = PartFile(folder, key, blob);
	for (auto i = 0; i != 200; ++i) {
		const auto at = random.bounded(int(data.size()));
		const auto size = random.bounded(int(data.size()) - at + 1);
		CHECK_THAT(part.read(at, size) == data.mid(at, size));
	}
	CHECK_THAT(!part.read(data.size() - 1, 2));
	CHECK_THAT(!PartFile(folder, key, Id{ 9 }).read(0, 1));
	CHECK_THAT(!ReadFile(PartFile::Path(folder, blob)).contains(
		data.mid(1000, 16)));
	return QString();
}

[[nodiscard]] QString Addresses() {
	for (const auto good : { "sync.example.com", "sync.example.com:8443",
		"127.0.0.1:8080", "[2001:db8::1]:443", "a-b.example" }) {
		CHECK_THAT(ValidAddress(QString::fromLatin1(good)));
	}
	for (const auto bad : { "", "Sync.example.com", "a.com/x", "a@b.com",
		"a.com?x", "a.com#x", "a.com\n", " a.com", "a.com:99999", "a..:x",
		":80", "http://a.com" }) {
		CHECK_THAT(!ValidAddress(QString::fromLatin1(bad)));
	}
	CHECK_THAT(!ValidAddress(QString(256, 'a')));
	for (const auto local : { "127.0.0.1", "localhost:80" }) {
		CHECK_THAT(IsThisComputer(QString::fromLatin1(local)));
	}
	for (const auto other : { "127.0.0.1.example.com", "localhost.com",
		"127.0.0.2", "localhost:80:80", "xlocalhost", "[::1]" }) {
		CHECK_THAT(!IsThisComputer(QString::fromLatin1(other)));
	}
	const auto here = u"127.0.0.1:8443"_q;
	const auto there = u"sync.example.com"_q;
	CHECK_THAT(MayMove(there, u"new.example.com:8443"_q));
	CHECK_THAT(!MayMove(there, here) && !MayMove(here, there));
	CHECK_THAT(!MayMove(here, u"localhost"_q) && !MayMove(there, u"a/b"_q));
	return QString();
}

[[nodiscard]] QString Links() {
	const auto id = QString(42, 'A') + 'E';
	const auto token = QString(21, 'B') + 'A';
	const auto join = [&](const QString &fields) {
		return ParseLink(u"tghub-sync://join?"_q + fields);
	};
	const auto h = u"h=sync.example.com"_q;
	const auto good = join(h + u"&id="_q + id + u"&t="_q + token);
	CHECK_THAT(good && good->address == u"sync.example.com"_q);
	CHECK_THAT(good->server[31] == 1 && good->server[0] == 0);
	CHECK_THAT(good->invite && (*good->invite)[15] == 0x04);
	CHECK_THAT(join(u"x=1&t="_q + token + u"&id="_q + id + '&' + h)
		== good);
	const auto server = Link{ good->address, good->server };
	CHECK_THAT(ParseLink(u" tghub-sync://server?"_q + h + u"&id="_q + id
		+ '\n') == server);
	for (const auto &bad : {
		h + u"&id="_q + id,
		h + u"&id="_q + id + u"&t="_q + token + '&' + h,
		h + u"&id="_q + id + u"&t="_q + token + u"&t="_q + token,
		h + u"&id="_q + id + u"&t="_q + token + 'A',
		h + u"&id="_q + id + u"&t="_q + token.first(21),
		h + u"&id="_q + id + u"&t="_q + QString(21, 'B') + 'B',
		h + u"&id="_q + id + u"=&t="_q + token,
		h + u"&id="_q + QString(43, '+') + u"&t="_q + token,
		u"h=user@example.com&id="_q + id + u"&t="_q + token,
		u"h&id="_q + id + u"&t="_q + token,
		u"id="_q + id + u"&t="_q + token,
		QString(),
	}) {
		CHECK_THAT(!join(bad));
	}
	CHECK_THAT(!ParseLink(u"https://join?"_q + h));
	return QString();
}

[[nodiscard]] bool WaitFor(
		const std::function<bool()> &ready,
		int timeout = 20'000) {
	auto timer = QElapsedTimer();
	timer.start();
	while (!ready()) {
		if (timer.elapsed() > timeout) {
			return false;
		}
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
	}
	return true;
}

// Answers every request with the same bytes.
class FakeServer final {
public:
	explicit FakeServer(const QByteArray &answer) {
		_server.listen(QHostAddress::LocalHost);
		QObject::connect(&_server, &QTcpServer::newConnection, [=, this] {
			while (const auto socket = _server.nextPendingConnection()) {
				++connections;
				QObject::connect(socket, &QTcpSocket::readyRead, [=, this] {
					_input += socket->readAll();
					const auto head = _input.indexOf("\r\n\r\n");
					if (head < 0 || _input.size() < head + 4 + kBody) {
						return;
					}
					requests.push_back(base::take(_input));
					if (answer.isEmpty()) {
						socket->abort();
					} else {
						socket->write(answer);
						socket->disconnectFromHost();
					}
				});
			}
		});
	}

	[[nodiscard]] QString address() const {
		return u"127.0.0.1:%1"_q.arg(_server.serverPort());
	}

	static constexpr auto kBody = 100'000;
	int connections = 0;
	std::vector<QByteArray> requests;

private:
	QTcpServer _server;
	QByteArray _input;

};

[[nodiscard]] QString Requests() {
	struct Result {
		int count = 0;
		std::optional<QByteArray> answer;
	};
	const auto body = QByteArray(FakeServer::kBody, 'b');
	const auto send = [&](Network &network) {
		auto result = Result();
		network.send(1, body, 1, [&](std::optional<QByteArray> answer) {
			++result.count;
			result.answer = std::move(answer);
		});
		// Some time more, for a second answer or a repeated request.
		auto since = QElapsedTimer();
		const auto answered = WaitFor([&] {
			if (result.count > 0 && !since.isValid()) {
				since.start();
			}
			return since.isValid() && since.hasExpired(200);
		});
		return answered ? result : Result();
	};
	const auto ask = [&](const QString &address, Route route) {
		auto network = Network();
		network.setAddress(address);
		network.setRoute(route);
		return send(network);
	};
	const auto failed = [](const Result &result) {
		return (result.count == 1) && !result.answer;
	};
	{
		auto server = FakeServer("HTTP/1.1 200 OK\r\n"
			"Set-Cookie: a=b\r\nContent-Length: 3\r\n\r\nabc");
		const auto result = ask(server.address(), Route());
		CHECK_THAT(result.count == 1 && result.answer == "abc");
		CHECK_THAT(server.requests.size() == 1);
		const auto &request = server.requests[0];
		CHECK_THAT(request.startsWith("POST /v1 HTTP/1.1\r\n"));
		CHECK_THAT(request.endsWith("\r\n\r\n" + body));
		const auto head = request.first(request.indexOf("\r\n\r\n"));
		CHECK_THAT(head.toLower().contains(
			"content-type: application/cbor"));
		CHECK_THAT(!head.toLower().contains("cookie"));
		CHECK_THAT(ask(server.address(), Route()).answer == "abc");
		CHECK_THAT(!server.requests[1].toLower().contains("cookie"));
	}
	for (const auto status : { "400 Bad", "404 No", "500 Error" }) {
		auto server = FakeServer(QByteArray("HTTP/1.1 ") + status
			+ "\r\nContent-Length: 2\r\n\r\nno");
		CHECK_THAT(ask(server.address(), Route()).answer == "no");
	}
	{
		auto other = FakeServer("HTTP/1.1 200 OK\r\n"
			"Content-Length: 1\r\n\r\nx");
		auto server = FakeServer("HTTP/1.1 307 Moved\r\nLocation: http://"
			+ other.address().toLatin1()
			+ "/v1\r\nContent-Length: 1\r\n\r\ny");
		CHECK_THAT(ask(server.address(), Route()).answer == "y");
		CHECK_THAT(other.connections == 0);
	}
	{
		// The connection breaks before the answer: it goes out once.
		auto server = FakeServer(QByteArray());
		CHECK_THAT(failed(ask(server.address(), Route())));
		CHECK_THAT(server.requests.size() == 1);
	}
	{
		auto server = FakeServer("HTTP/1.1 200 OK\r\n"
			"Content-Length: 9\r\n\r\nabc");
		CHECK_THAT(failed(ask(server.address(), Route())));
	}
	{
		auto server = FakeServer("HTTP/1.1 200 OK\r\n\r\n"
			+ QByteArray(16 * 1024 * 1024 + 1, 'x'));
		CHECK_THAT(failed(ask(server.address(), Route())));
	}
	{
		auto server = FakeServer("HTTP/1.1 200 OK\r\n"
			"Content-Length: 1\r\n\r\nx");
		const auto other = u"sync.invalid"_q;
		const auto proxy = [](quint16 port) {
			return Route{ Route::Type::Proxy, QNetworkProxy(
				QNetworkProxy::HttpProxy,
				u"127.0.0.1"_q,
				port) };
		};
		const auto down = proxy(1); // Nobody listens there.
		const auto refused = Route{ Route::Type::Refused };
		CHECK_THAT(failed(ask(other, refused)));
		CHECK_THAT(failed(ask(other, down)));

		// This computer is reached without it.
		CHECK_THAT(ask(server.address(), refused).answer == "x");
		CHECK_THAT(ask(server.address(), down).answer == "x");
		CHECK_THAT(server.connections == 2);

		// But not what comes after it, with the same connection.
		auto asked = QByteArray();
		auto between = QTcpServer();
		between.listen(QHostAddress::LocalHost);
		QObject::connect(&between, &QTcpServer::newConnection, [&] {
			const auto socket = between.nextPendingConnection();
			QObject::connect(socket, &QTcpSocket::readyRead, [&, socket] {
				asked += socket->readAll();
				socket->write("HTTP/1.1 502 No\r\n"
					"Content-Length: 0\r\n\r\n");
				socket->disconnectFromHost();
			});
		});
		auto network = Network();
		network.setRoute(proxy(between.serverPort()));
		network.setAddress(server.address());
		CHECK_THAT(send(network).answer == "x");
		CHECK_THAT(asked.isEmpty());
		network.setAddress(other);
		CHECK_THAT(failed(send(network)));
		CHECK_THAT(asked.startsWith("CONNECT sync.invalid:443 "));
	}
	return QString();
}

} // namespace

int main(int argc, char *argv[]) {
	auto application = QCoreApplication(argc, argv);
	const auto arguments = application.arguments();
	if (arguments.size() > 3 && arguments[1] == u"server"_q) {
		return TestWithServer(arguments.mid(2));
	}
	return Test::NamedChecks::Run({
		{ "examples of the guide", GuideExamples },
		{ "what the engine tells", WhatIsTold },
		{ "numbers and texts", Numbers },
		{ "damaged input", DamagedInput },
		{ "rows are kept", RowsKeep },
		{ "rows after a crash", RowsTorn },
		{ "parts of a file", Parts },
		{ "addresses", Addresses },
		{ "links", Links },
		{ "requests", Requests },
	});
}
