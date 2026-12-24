/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_network.h"

#include "base/basic_types.h"
#include "base/algorithm.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkCookie>
#include <QtNetwork/QNetworkCookieJar>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace TGHub::Sync {
namespace {

constexpr auto kMaxAddress = 255;
constexpr auto kMaxAnswer = 16 * 1024 * 1024;

// One of the requests waits on the server for news for up to 50 seconds.
constexpr auto kMinTimeout = 60;

// A body that can't be read twice. A request goes out once: without this Qt
// repeats it by itself when the connection breaks before the answer.
class Body final : public QIODevice {
public:
	explicit Body(const QByteArray &data) : _data(data) {
		open(QIODevice::ReadOnly | QIODevice::Unbuffered);
	}

	bool isSequential() const override {
		return true;
	}
	qint64 bytesAvailable() const override {
		return _data.size() - _position + QIODevice::bytesAvailable();
	}

private:
	qint64 readData(char *to, qint64 limit) override {
		const auto count = std::min(limit, _data.size() - _position);
		if (count <= 0) {
			return -1;
		}
		memcpy(to, _data.constData() + _position, count);
		_position += count;
		return count;
	}
	qint64 writeData(const char *, qint64) override {
		return -1;
	}

	const QByteArray _data;
	qint64 _position = 0;

};

class NoCookies final : public QNetworkCookieJar {
public:
	QList<QNetworkCookie> cookiesForUrl(const QUrl &) const override {
		return {};
	}
	bool setCookiesFromUrl(
			const QList<QNetworkCookie> &,
			const QUrl &) override {
		return false;
	}
};

[[nodiscard]] QUrl UrlFor(const QString &address) {
	return QUrl((IsThisComputer(address) ? u"http://"_q : u"https://"_q)
		+ address
		+ u"/v1"_q);
}

} // namespace

struct Network::Request {
	std::unique_ptr<Body> body;
	std::unique_ptr<QTimer> timer;
	QNetworkReply *reply = nullptr;
	QByteArray answer;
	Done done;
};

bool ValidAddress(const QString &address) {
	static const auto kAllowed = QRegularExpression(u"^[a-z0-9.:\\[\\]-]+$"_q);
	if (address.isEmpty()
		|| address.size() > kMaxAddress
		|| address.endsWith('\n')
		|| !kAllowed.match(address).hasMatch()) {
		return false;
	}
	const auto url = QUrl(u"https://"_q + address + '/', QUrl::StrictMode);
	return url.isValid()
		&& !url.host().isEmpty()
		&& url.userInfo().isEmpty()
		&& url.path() == u"/"_q;
}

bool IsThisComputer(const QString &address) {
	static const auto kLocal = QRegularExpression(
		u"^(127\\.0\\.0\\.1|localhost)(:[0-9]{1,5})?$"_q);
	return kLocal.match(address).hasMatch();
}

bool MayMove(const QString &from, const QString &to) {
	return ValidAddress(to) && !IsThisComputer(from) && !IsThisComputer(to);
}

Route RouteTo(const QString &address, const Route &route) {
	return IsThisComputer(address) ? Route() : route;
}

Network::Network() = default;

Network::~Network() {
	cancelAll();
}

void Network::setAddress(const QString &address) {
	_address = ValidAddress(address) ? address : QString();
}

void Network::setRoute(const Route &route) {
	if (_route == route && _manager) {
		return;
	}
	_route = route;
	auto ids = std::vector<quint64>();
	for (const auto &[id, request] : _requests) {
		ids.push_back(id);
	}
	for (const auto id : ids) {
		fail(id);
	}
	_manager = nullptr;
}

void Network::send(
		quint64 id,
		const QByteArray &body,
		int timeout,
		Done done) {
	cancel(id);

	auto &request = _requests[id];
	request = std::make_unique<Request>();
	request->done = std::move(done);
	request->timer = std::make_unique<QTimer>();
	request->timer->setSingleShot(true);
	connect(request->timer.get(), &QTimer::timeout, this, [=] {
		fail(id);
	});
	const auto route = RouteTo(_address, _route);
	if (_address.isEmpty() || route.type == Route::Type::Refused) {
		request->timer->start(0);
		return;
	}
	request->timer->start(std::max(timeout, kMinTimeout) * 1000);

	if (!_manager) {
		_manager = std::make_unique<QNetworkAccessManager>();
		_manager->setCookieJar(new NoCookies());
		_manager->setAutoDeleteReplies(false);
	}
	// Each time: the address may have changed since.
	_manager->setProxy(route.type == Route::Type::Proxy
		? route.proxy
		: QNetworkProxy(QNetworkProxy::NoProxy));

	auto info = QNetworkRequest(UrlFor(_address));
	info.setHeader(
		QNetworkRequest::ContentTypeHeader,
		QByteArray("application/cbor"));
	info.setHeader(QNetworkRequest::ContentLengthHeader, body.size());
	info.setHeader(QNetworkRequest::UserAgentHeader, QByteArray("TGHub"));
	info.setRawHeader("Accept", "application/cbor");
	info.setRawHeader("Accept-Language", "*");
	info.setRawHeader("Accept-Encoding", "identity");
	info.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::ManualRedirectPolicy);
	info.setAttribute(
		QNetworkRequest::CookieLoadControlAttribute,
		QNetworkRequest::Manual);
	info.setAttribute(
		QNetworkRequest::CookieSaveControlAttribute,
		QNetworkRequest::Manual);
	info.setAttribute(
		QNetworkRequest::AuthenticationReuseAttribute,
		QNetworkRequest::Manual);
	info.setAttribute(
		QNetworkRequest::CacheLoadControlAttribute,
		QNetworkRequest::AlwaysNetwork);
	info.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
	info.setAttribute(
		QNetworkRequest::DoNotBufferUploadDataAttribute,
		true);
	info.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);

	request->body = std::make_unique<Body>(body);
	const auto reply = _manager->post(info, request->body.get());
	request->reply = reply;
	connect(reply, &QIODevice::readyRead, this, [=] { received(id); });
	connect(reply, &QNetworkReply::finished, this, [=] { finished(id); });
}

void Network::received(quint64 id) {
	const auto i = _requests.find(id);
	if (i == end(_requests) || !i->second->reply) {
		return;
	}
	const auto request = i->second.get();
	const auto left = kMaxAnswer - request->answer.size();
	request->answer += request->reply->read(left + 1);
	if (request->answer.size() > kMaxAnswer) {
		fail(id);
	}
}

void Network::finished(quint64 id) {
	received(id);

	const auto i = _requests.find(id);
	if (i == end(_requests)) {
		return;
	}
	const auto reply = i->second->reply;
	const auto status = reply->attribute(
		QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const auto broken = (reply->error() != QNetworkReply::NoError)
		&& (reply->error() < QNetworkReply::ContentAccessDenied);
	if (!status || broken) {
		fail(id);
		return;
	}
	auto request = std::move(i->second);
	_requests.erase(i);
	const auto done = std::move(request->done);
	const auto answer = std::move(request->answer);
	drop(std::move(request));
	done(answer);
}

void Network::fail(quint64 id) {
	const auto i = _requests.find(id);
	if (i == end(_requests)) {
		return;
	}
	auto request = std::move(i->second);
	_requests.erase(i);
	const auto done = std::move(request->done);
	drop(std::move(request));
	done(std::nullopt);
}

void Network::cancel(quint64 id) {
	const auto i = _requests.find(id);
	if (i == end(_requests)) {
		return;
	}
	auto request = std::move(i->second);
	_requests.erase(i);
	drop(std::move(request));
}

void Network::cancelAll() {
	while (!_requests.empty()) {
		cancel(_requests.begin()->first);
	}
}

void Network::drop(std::unique_ptr<Request> request) {
	request->timer.release()->deleteLater();
	if (const auto reply = base::take(request->reply)) {
		disconnect(reply, nullptr, this, nullptr);
		reply->abort();
		reply->deleteLater();
	}
	if (request->body) {
		request->body.release()->deleteLater();
	}
}

} // namespace TGHub::Sync
