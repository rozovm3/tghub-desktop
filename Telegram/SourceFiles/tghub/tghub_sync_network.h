/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QObject>
#include <QtNetwork/QNetworkProxy>

#include <functional>
#include <map>
#include <memory>
#include <optional>

class QNetworkAccessManager;
class QNetworkReply;

// Everything TGHub Sync sends goes through here: POST https://<address>/v1.
namespace TGHub::Sync {

// The way to the server: the same as Telegram's, so that Sync does not give
// away an address that a proxy hides.
struct Route {
	enum class Type {
		Direct,
		Proxy,
		Refused, // This proxy can't carry HTTPS: no connection at all.
	};
	Type type = Type::Direct;
	QNetworkProxy proxy;

	friend inline bool operator==(const Route&, const Route&) = default;
};

// A host in small letters, perhaps with a port.
[[nodiscard]] bool ValidAddress(const QString &address);

// Only this computer may be reached without encryption: for tests.
[[nodiscard]] bool IsThisComputer(const QString &address);

// Whether the server may send this device from one address to another one:
// never to or from this computer.
[[nodiscard]] bool MayMove(const QString &from, const QString &to);

// A proxy has nothing to hide on the way to this computer, and would look for
// the server on its own one.
[[nodiscard]] Route RouteTo(const QString &address, const Route &route);

class Network final : public QObject {
public:
	// Nothing: no answer from the server.
	using Done = std::function<void(std::optional<QByteArray>)>;

	Network();
	~Network();

	void setAddress(const QString &address);
	void setRoute(const Route &route);

	// Is called exactly once, unless the request was cancelled.
	void send(quint64 id, const QByteArray &body, int timeout, Done done);
	void cancel(quint64 id);
	void cancelAll();

private:
	struct Request;

	void received(quint64 id);
	void finished(quint64 id);
	void fail(quint64 id);
	void drop(std::unique_ptr<Request> request);

	QString _address;
	Route _route;
	std::unique_ptr<QNetworkAccessManager> _manager;
	std::map<quint64, std::unique_ptr<Request>> _requests;

};

} // namespace TGHub::Sync
