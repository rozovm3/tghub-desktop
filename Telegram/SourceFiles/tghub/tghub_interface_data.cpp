/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_interface_data.h"

#include "core/application.h"
#include "countries/countries_instance.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_peer_values.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "info/profile/info_profile_values.h"
#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings.h"
#include "tghub/tghub_interface.h"
#include "tghub/tghub_lang.h"
#include "ui/painter.h"
#include "ui/text/format_values.h"
#include "ui/text/text_utilities.h"
#include "window/window_controller.h"
#include "styles/style_dialogs.h"

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

namespace Lang {

// Defined in lang_tag.cpp, not in its header: everything includes that one.
void SetTghubCountDecimal(QString(*format)(int64 number));

} // namespace Lang

namespace TGHub::Interface {
namespace {

constexpr auto kBotApiChannelShift = 1'000'000'000'000LL;

[[nodiscard]] QString FilePath() {
	return cWorkingDir() + u"tdata/tghub_interface.json"_q;
}

void Load() {
	auto file = QFile(FilePath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	Store::Instance().apply(
		QJsonDocument::fromJson(file.readAll()).object());
}

void Save() {
	const auto data = Store::Instance().values();
	auto file = QSaveFile(FilePath());
	if (!file.open(QIODevice::WriteOnly)
		|| (file.write(QJsonDocument(data).toJson()) < 0)
		|| !file.commit()) {
		LOG(("TGHub Error: could not save the interface settings."));
	}
}

void EnumerateSessions(Fn<void(not_null<Main::Session*>)> callback) {
	if (!Core::IsAppLaunched()) {
		return;
	}
	for (const auto &account : Core::App().domain().orderedAccounts()) {
		if (const auto session = account->maybeSession()) {
			callback(session);
		}
	}
}

void RefreshOnlineTexts(not_null<Main::Session*> session) {
	session->data().enumerateUsers([&](not_null<UserData*> user) {
		if (user->lastseen().onlineTill()) {
			session->changes().peerUpdated(
				user,
				Data::PeerUpdate::Flag::OnlineStatus);
		}
	});
}

void RefreshMembersCounts(not_null<Main::Session*> session) {
	const auto refresh = [&](not_null<PeerData*> peer) {
		session->changes().peerUpdated(
			peer,
			Data::PeerUpdate::Flag::Members);
	};
	session->data().enumerateGroups(refresh);
	session->data().enumerateBroadcasts(refresh);
}

void Refresh(Option option) {
	switch (option) {
	case Option::NoTails:
	case Option::NoSideShare:
	case Option::ForwardsCount:
	case Option::PollResults:
		EnumerateSessions([](not_null<Main::Session*> session) {
			session->data().tghubRefreshViews();
		});
		break;
	case Option::Seconds:
		EnumerateSessions([](not_null<Main::Session*> session) {
			session->data().tghubRefreshViews();
			RefreshOnlineTexts(session);
		});
		break;
	case Option::ExactNumbers:
		EnumerateSessions([](not_null<Main::Session*> session) {
			session->data().tghubRefreshViews();
			RefreshMembersCounts(session);
		});
		break;
	case Option::RelativeOnline:
		EnumerateSessions(RefreshOnlineTexts);
		break;
	default:
		return;
	}
}

void RepaintWindows() {
	if (Core::IsAppLaunched()) {
		Core::App().enumerateWindows([](not_null<Window::Controller*> window) {
			window->widget()->update();
		});
	}
}

[[nodiscard]] QString FormatDecimal(int64 number) {
	if (!Has(Option::ExactNumbers)) {
		return QLocale().toString(number);
	}
	const auto id = Lang::LanguageIdOrDefault(Lang::Id());
	return QLocale(id.section('-', 0, 0)).toString(number);
}

[[nodiscard]] int32 PeerDcId(not_null<PeerData*> peer) {
	const auto location = peer->userpicLocation();
	const auto file = std::get_if<StorageFileLocation>(
		&location.file().data);
	return file ? int32(file->dcId()) : 0;
}

} // namespace

void Start() {
	static auto lifetime = rpl::lifetime();
	Load();
	Lang::SetTghubCountDecimal(FormatDecimal);

	Store::Instance().anyChanges(
	) | rpl::on_next([] {
		Save();
	}, lifetime);

	Changes(
	) | rpl::on_next([](Option option) {
		Refresh(option);
		RepaintWindows();
	}, lifetime);
}

QString FormatPeerId(not_null<const PeerData*> peer) {
	const auto botApi = (ShownPeerIds() == PeerIds::BotApi);
	if (const auto user = peer->asUser()) {
		return QString::number(peerToUser(user->id).bare);
	} else if (const auto chat = peer->asChat()) {
		const auto id = int64(peerToChat(chat->id).bare);
		return QString::number(botApi ? -id : id);
	}
	const auto id = int64(peerToChannel(peer->id).bare);
	return QString::number(botApi ? -(kBotApiChannelShift + id) : id);
}

rpl::producer<TextWithEntities> PeerIdValue(not_null<PeerData*> peer) {
	return rpl::combine(
		ShownPeerIdsValue(),
		peer->session().changes().peerFlagsValue(
			peer,
			Data::PeerUpdate::Flag::Photo)
	) | rpl::map([=](PeerIds ids, const auto &) {
		if (ids == PeerIds::Hidden) {
			return TextWithEntities();
		}
		auto result = FormatPeerId(peer);
		if (const auto dcId = PeerDcId(peer)) {
			result += u" \u00B7 DC %1"_q.arg(dcId);
		}
		return tr::marked(result);
	});
}

rpl::producer<TextWithEntities> OwnPhoneValue(
		not_null<UserData*> self,
		rpl::producer<TextWithEntities> phone) {
	return rpl::combine(
		std::move(phone),
		Interface::Value(Option::HidePhone),
		Info::Profile::UsernameValue(self, true),
		TGHub::Value(Phrase::NumberHidden)
	) | rpl::map([](
			const TextWithEntities &phone,
			bool hide,
			const TextWithEntities &username,
			const QString &hidden) {
		return !hide
			? phone
			: !username.text.isEmpty()
			? tr::marked(username.text)
			: tr::marked(hidden);
	});
}

rpl::producer<TextWithEntities> OwnPhoneRowValue(
		not_null<UserData*> user,
		rpl::producer<TextWithEntities> phone,
		bool withUsernameRow) {
	if (!user->isSelf()) {
		return phone;
	}
	return rpl::combine(
		std::move(phone),
		Interface::Value(Option::HidePhone),
		Info::Profile::UsernameValue(user, true),
		TGHub::Value(Phrase::NumberHidden)
	) | rpl::map([=](
			const TextWithEntities &phone,
			bool hide,
			const TextWithEntities &username,
			const QString &hidden) {
		return !hide
			? phone
			: (withUsernameRow && !username.text.isEmpty())
			? TextWithEntities()
			: tr::marked(hidden);
	});
}

QString OwnPhoneHint(const QString &phone) {
	const auto formatted = Ui::FormatPhone(phone);
	if (!Has(Option::HidePhone)) {
		return formatted;
	}
	auto digits = phone;
	digits.remove(QChar::Space).remove('+');
	const auto code = int(Countries::Instance().format({
		.phone = digits,
		.onlyCode = true,
	}).code.size());
	auto result = formatted;
	auto index = 0;
	for (auto &ch : result) {
		if (ch.isDigit()) {
			if (index >= code && index + 2 < int(digits.size())) {
				ch = QChar(0x2022);
			}
			++index;
		}
	}
	return result;
}

void PaintOnlineDot(
		QPainter &p,
		not_null<HistoryView::Element*> view,
		not_null<PeerData*> from,
		int left,
		int top,
		int size) {
	const auto user = from->asUser();
	const auto peer = view->data()->history()->peer;
	if (!user
		|| user->isSelf()
		|| !(peer->isChat() || peer->isMegagroup())
		|| !Has(Option::OnlineDots)
		|| !Data::IsUserOnline(user)) {
		return;
	}
	user->owner().watchForOffline(user);

	auto hq = PainterHighQualityEnabler(p);
	const auto badge = st::dialogsOnlineBadgeSize;
	auto pen = QPen(st::dialogsBg->c);
	pen.setWidthF(st::dialogsOnlineBadgeStroke);
	p.setPen(pen);
	p.setBrush(st::dialogsOnlineBadgeFg);
	p.drawEllipse(QRectF(
		left + size - badge,
		top + size - badge,
		badge,
		badge));
}

} // namespace TGHub::Interface
