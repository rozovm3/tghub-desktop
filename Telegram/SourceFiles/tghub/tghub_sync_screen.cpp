/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_sync_screen.h"

#include "base/call_delayed.h"
#include "base/unixtime.h"
#include "core/application.h"
#include "core/core_screenshot_protection.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "settings/settings_common_session.h"
#include "tghub/tghub_ghost.h"
#include "tghub/tghub_saving.h"
#include "tghub/tghub_settings.h"
#include "tghub/tghub_sync.h"
#include "tghub/tghub_sync_client.h"
#include "tghub/tghub_sync_lang.h"
#include "ui/boxes/choose_date_time.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_intro.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

namespace TGHub::Sync {
namespace {

using Controller = Window::SessionController;

// So that a new device isn't let in by a click meant for something else.
constexpr auto kAllowDelay = crl::time(2000);
constexpr auto kCodeGroup = 3;
constexpr auto kCodeLimit = 32;
constexpr auto kStolenDefault = TimeId(24 * 60 * 60);
constexpr auto kHiddenShown = 200;
constexpr auto kHiddenText = 500;

[[nodiscard]] QString Phrase(SyncPhrase phrase) {
	return TGHub::Text(phrase);
}

[[nodiscard]] QString PhraseWithTime(SyncPhrase phrase, const QString &time) {
	return Phrase(phrase).replace(u"{time}"_q, time);
}

[[nodiscard]] QString FormatDate(uint64 seconds) {
	return langDateTime(base::unixtime::parse(TimeId(std::min(
		seconds,
		uint64(std::numeric_limits<TimeId>::max())))));
}

[[nodiscard]] QString FormatCode(const QString &code) {
	auto result = QString();
	for (auto i = 0; i != code.size(); ++i) {
		if (i && !(i % kCodeGroup)) {
			result.append(' ');
		}
		result.append(code[i]);
	}
	return result;
}

// The names are of the other device's own choice.
[[nodiscard]] QString DeviceTitle(const Session &session) {
	const auto name = session.deviceModel.isEmpty()
		? session.platform
		: session.deviceModel;
	return name.isEmpty()
		? Phrase(SyncPhrase::UnknownDevice)
		: name.simplified();
}

[[nodiscard]] QString ForkedDevice(const View &view) {
	if (view.stage != Stage::Dishonest || !view.forked) {
		return QString();
	}
	const auto i = ranges::find(view.devices, *view.forked, &Device::id);
	return (i != end(view.devices))
		? DeviceTitle(i->session)
		: Phrase(SyncPhrase::UnknownDevice);
}

[[nodiscard]] QString StatusText(const View &view) {
	if (view.stage == Stage::Leaving) {
		return Phrase(SyncPhrase::Leaving);
	} else if (view.stage == Stage::Creating
		|| view.stage == Stage::Joining) {
		return Phrase(SyncPhrase::StatusConnecting);
	} else if (view.stage != Stage::Connected || view.refused) {
		return Phrase(SyncPhrase::StatusStopped);
	}
	using State = HostStatus::State;
	switch (view.status.state) {
	case State::Synced: return view.status.queued
		? Phrase(SyncPhrase::StatusSyncing)
		: Phrase(SyncPhrase::StatusSynced);
	case State::Offline: return Phrase(SyncPhrase::StatusOffline);
	case State::Stopped:
	case State::Damaged: return Phrase(SyncPhrase::StatusStopped);
	case State::Failed: return Phrase(SyncPhrase::StatusFailed);
	}
	return Phrase(SyncPhrase::StatusSyncing);
}

[[nodiscard]] QString FailureText(PairingFailure failure, bool shown) {
	switch (failure) {
	case PairingFailure::Code: return Phrase(shown
		? SyncPhrase::WrongCodeHere
		: SyncPhrase::WrongCode);
	case PairingFailure::Timeout: return Phrase(SyncPhrase::CodeTimeout);
	case PairingFailure::Refused: return Phrase(SyncPhrase::CodeRefused);
	case PairingFailure::Suspicious: return Phrase(SyncPhrase::Suspicious);
	case PairingFailure::Full: return Phrase(SyncPhrase::TooManyDevices);
	}
	return Phrase(SyncPhrase::RemoveFailed);
}

[[nodiscard]] std::optional<SyncPhrase> StagePhrase(Stage stage) {
	switch (stage) {
	case Stage::Removed: return SyncPhrase::RemovedHere;
	case Stage::LogLost: return SyncPhrase::LogLost;
	case Stage::Dishonest: return SyncPhrase::Dishonest;
	case Stage::Damaged: return SyncPhrase::Damaged;
	}
	return std::nullopt;
}

void AddText(
		not_null<Ui::GenericBox*> box,
		not_null<Ui::VerticalLayout*> container,
		const QString &text,
		const style::FlatLabel &st) {
	container->add(
		object_ptr<Ui::FlatLabel>(container, text, st),
		style::margins(
			st::boxRowPadding.left(),
			0,
			st::boxRowPadding.right(),
			st::boxRowPadding.left() / 2),
		style::al_justify);
}

// Fills the container again with every change of what is chosen of the view,
// never while a click on something in it is handled.
template <typename Chosen>
void Refill(
		not_null<Ui::RpWidget*> guard,
		not_null<Client*> client,
		Fn<Chosen(const View&)> choose,
		Fn<void(const Chosen&)> fill) {
	fill(choose(client->view()));
	client->value(
	) | rpl::map(
		choose
	) | rpl::distinct_until_changed(
	) | rpl::skip(1) | rpl::on_next([=](const Chosen &chosen) {
		crl::on_main(guard, [=] {
			fill(chosen);
		});
	}, guard->lifetime());
}

void InviteBox(
		not_null<Ui::GenericBox*> box,
		not_null<Controller*> controller,
		not_null<Client*> client) {
	box->setTitle(Value(SyncPhrase::ConnectDevice));
	box->setWidth(st::boxWideWidth);
	box->setCloseByOutsideClick(false);

	const auto weak = base::make_weak(client);
	const auto content = box->verticalLayout()->add(
		object_ptr<Ui::VerticalLayout>(box->verticalLayout()));
	Core::App().screenshotProtection().addContentReason(
		box->window(),
		rpl::single(true),
		box->lifetime());

	client->invite();
	Refill<Pairing>(box, client, &View::pairing, [=](const Pairing &pairing) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		content->clear();
		box->clearButtons();
		const auto close = [=] { box->closeBox(); };
		if (pairing.done) {
			controller->showToast(Phrase(SyncPhrase::Paired));
			box->closeBox();
			return;
		} else if (const auto failure = pairing.failure) {
			if (pairing.tooYoung) {
				AddText(
					box,
					content,
					Phrase(SyncPhrase::TooYoungInvite),
					st::boxLabel);
				box->addButton(tr::lng_close(), close);
				content->resizeToWidth(st::boxWideWidth);
				return;
			}
			AddText(box, content, FailureText(*failure, true), st::boxLabel);
			const auto insist = pairing.suspicious
				|| (*failure == PairingFailure::Suspicious);
			if (*failure != PairingFailure::Full) {
				box->addButton(Value(insist
					? SyncPhrase::ShowAnyway
					: SyncPhrase::NewCode
				), crl::guard(weak, [=] { strong->invite(insist); }));
			}
			box->addButton(tr::lng_close(), close);
		} else if (const auto &asks = pairing.asks) {
			AddText(
				box,
				content,
				Phrase(SyncPhrase::AllowSure),
				st::boxLabel);
			AddText(box, content, DeviceTitle(*asks), st::boxTitle);
			AddText(
				box,
				content,
				asks->platform.simplified()
					+ '\n'
					+ PhraseWithTime(
						SyncPhrase::DeviceLogin,
						FormatDate(asks->dateCreated)),
				st::boxLabel);
			AddText(
				box,
				content,
				Phrase(SyncPhrase::AllowAbout),
				st::boxDividerLabel);
			const auto allow = box->addButton(
				Value(SyncPhrase::Allow),
				crl::guard(weak, [=] { strong->approve(true); }));
			allow->setDisabled(true);
			allow->setTextFgOverride(st::windowSubTextFg->c);
			base::call_delayed(kAllowDelay, allow.data(), [=] {
				allow->setDisabled(false);
				allow->setTextFgOverride(std::nullopt);
			});
			box->addButton(
				Value(SyncPhrase::Decline),
				crl::guard(weak, [=] { strong->approve(false); }));
		} else if (const auto &code = pairing.code) {
			AddText(
				box,
				content,
				Phrase(SyncPhrase::CodeAbout),
				st::boxLabel);
			AddText(
				box,
				content,
				FormatCode(code->code),
				st::introCoverTitle);
			AddText(
				box,
				content,
				PhraseWithTime(SyncPhrase::CodeUntil, QLocale().toString(
					base::unixtime::parse(TimeId(code->until / 1000)).time(),
					QLocale::ShortFormat)),
				st::boxDividerLabel);
			box->addButton(tr::lng_cancel(), close);
		} else {
			AddText(box, content, Phrase(pairing.waits
				? SyncPhrase::StatusConnecting
				: SyncPhrase::CodeWait), st::boxLabel);
			box->addButton(tr::lng_cancel(), close);
		}
		content->resizeToWidth(st::boxWideWidth);
	});
	box->boxClosing(
	) | rpl::on_next(crl::guard(weak, [=] {
		if (!client->view().pairing.done) {
			client->stopPairing();
		}
	}), box->lifetime());
}

void JoinBox(
		not_null<Ui::GenericBox*> box,
		not_null<Controller*> controller,
		not_null<Client*> client,
		const Link &link) {
	box->setTitle(Value(SyncPhrase::EnterCode));
	box->setWidth(st::boxWideWidth);
	box->setCloseByOutsideClick(false);

	const auto weak = base::make_weak(client);
	AddText(box, box->verticalLayout(), link.address, st::boxDividerLabel);
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		Value(SyncPhrase::EnterCode)));
	field->setMaxLength(kCodeLimit);
	box->setFocusCallback([=] { field->setFocusFast(); });
	const auto about = box->verticalLayout()->add(
		object_ptr<Ui::VerticalLayout>(box->verticalLayout()));
	Ui::AddSkip(box->verticalLayout());

	const auto begun = box->lifetime().make_state<bool>(false);
	const auto submit = crl::guard(weak, [=] {
		const auto code = field->getLastText().trimmed();
		if (code.isEmpty()) {
			field->showError();
		} else if (!*begun || !client->view().pairing.waits) {
			*begun = true;
			client->join(link, code);
		}
	});
	field->submits(
	) | rpl::on_next([=] { submit(); }, field->lifetime());

	Refill<Pairing>(box, client, &View::pairing, [=](const Pairing &pairing) {
		about->clear();
		box->clearButtons();
		if (*begun && pairing.done) {
			controller->showToast(Phrase(SyncPhrase::Paired));
			box->closeBox();
			return;
		}
		const auto waits = *begun && pairing.waits;
		field->setEnabled(!waits);
		if (waits) {
			AddText(
				box,
				about,
				Phrase(SyncPhrase::CodeWaitOther),
				st::boxLabel);
		} else {
			if (*begun && pairing.failure) {
				AddText(
					box,
					about,
					FailureText(*pairing.failure, false),
					st::boxLabel);
				field->showError();
			}
			box->addButton(Value(SyncPhrase::Allow), submit);
		}
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		about->resizeToWidth(st::boxWideWidth);
	});
	box->boxClosing(
	) | rpl::on_next(crl::guard(weak, [=] {
		if (*begun && client->view().stage == Stage::Joining) {
			client->stopPairing();
		}
	}), box->lifetime());
}

void ShowInform(not_null<Controller*> controller, SyncPhrase phrase) {
	controller->show(Ui::MakeInformBox(Value(phrase)));
}

// The first choice makes a new Sync, the other one asks for a code.
void ConnectBox(
		not_null<Ui::GenericBox*> box,
		not_null<Controller*> controller,
		not_null<Client*> client,
		const Link &link) {
	box->setTitle(Value(SyncPhrase::ConnectSure));
	box->setWidth(st::boxWideWidth);
	const auto content = box->verticalLayout();
	AddText(box, content, link.address, st::boxLabel);
	const auto weak = base::make_weak(client);
	const auto add = [&](SyncPhrase phrase, Fn<void()> chosen) {
		Settings::AddButtonWithIcon(
			content,
			Value(phrase),
			st::settingsButtonNoIcon
		)->setClickedCallback(crl::guard(weak, std::move(chosen)));
	};
	add(SyncPhrase::FirstDevice, [=] {
		if (!client->canCreate(link)) {
			ShowInform(controller, SyncPhrase::NeedInvite);
			return;
		}
		client->create(link);
		box->closeBox();
		controller->showSettings(SettingsId());
	});
	add(SyncPhrase::OtherDevice, [=] {
		controller->show(Box(JoinBox, controller, client, link));
		box->closeBox();
	});
	Ui::AddSkip(content);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

[[nodiscard]] QString TermText(int days) {
	return days
		? Phrase(SyncPhrase::TermDays).replace(
			u"{count}"_q,
			QString::number(days))
		: Phrase(SyncPhrase::TermForever);
}

[[nodiscard]] QString TermsHereText(not_null<Main::Session*> session) {
	const auto here = Saving::Get(session);
	return Phrase(SyncPhrase::TermsHere).replace(
		u"{private}"_q,
		TermText(here.retention(Saving::Kind::Private))
	).replace(
		u"{groups}"_q,
		TermText(here.retention(Saving::Kind::Groups))
	).replace(
		u"{channels}"_q,
		TermText(here.retention(Saving::Kind::Channels)));
}

// What others have erased waits here for a week, and goes with Sync.
void DisconnectBox(not_null<Ui::GenericBox*> box, not_null<Client*> client) {
	const auto weak = base::make_weak(client);
	const auto leave = [=](bool restore) {
		if (const auto strong = weak.get()) {
			strong->leave(restore);
		}
		box->closeBox();
	};
	box->setTitle(Value(SyncPhrase::Disconnect));
	AddText(
		box,
		box->verticalLayout(),
		Phrase(SyncPhrase::DisconnectSure),
		st::boxLabel);
	if (const auto erased = client->countErased()) {
		AddText(
			box,
			box->verticalLayout(),
			Phrase(SyncPhrase::DisconnectErased).replace(
				u"{count}"_q,
				QString::number(erased)),
			st::boxLabel);
		Settings::AddButtonWithIcon(
			box->verticalLayout(),
			Value(SyncPhrase::DisconnectRestore),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] { leave(true); });
	}
	box->addButton(
		tr::lng_settings_disconnect(),
		[=] { leave(false); },
		st::attentionBoxButton);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void TermsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Main::Session*> session,
		not_null<Client*> client) {
	using Terms = std::pair<int, int>; // Of the messages and of the media.
	box->setTitle(Value(SyncPhrase::Terms));
	box->setWidth(st::boxWideWidth);
	AddText(
		box,
		box->verticalLayout(),
		Phrase(SyncPhrase::TermsAbout),
		st::boxLabel);
	AddText(
		box,
		box->verticalLayout(),
		TermsHereText(session),
		st::boxLabel);
	const auto content = box->verticalLayout()->add(
		object_ptr<Ui::VerticalLayout>(box->verticalLayout()));
	const auto weak = base::make_weak(client);
	Refill<Terms>(box, client, [](const View &view) {
		return Terms{ view.serverCopies, view.serverMedia };
	}, [=](const Terms &terms) {
		const auto &[copies, media] = terms;
		content->clear();
		AddText(
			box,
			content,
			Phrase(SyncPhrase::TermsServer).replace(
				u"{copies}"_q,
				TermText(copies)
			).replace(u"{media}"_q, TermText(media)),
			st::boxLabel);
		if (copies || media) {
			Settings::AddButtonWithIcon(
				content,
				Value(SyncPhrase::TermsServerForever),
				st::settingsButtonNoIcon
			)->setClickedCallback(crl::guard(weak, [=] {
				client->keepOnServer();
			}));
			AddText(
				box,
				content,
				Phrase(SyncPhrase::TermsWeek),
				st::boxDividerLabel);
		}
		content->resizeToWidth(st::boxWideWidth);
	});
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

void HiddenBox(
		not_null<Ui::GenericBox*> box,
		not_null<Main::Session*> session,
		not_null<Client*> client) {
	box->setTitle(Value(SyncPhrase::HiddenShow));
	box->setWidth(st::boxWideWidth);
	auto list = client->listHidden();
	ranges::sort(list, ranges::greater(), [](const auto &entry) {
		return entry.date;
	});
	const auto content = box->verticalLayout();
	for (const auto &entry : list | ranges::views::take(kHiddenShown)) {
		const auto peer = session->data().peerLoaded(entry.peer);
		const auto date = FormatDate(uint64(entry.date));
		AddText(
			box,
			content,
			(peer ? (peer->name() + u", "_q + date) : date)
				+ '\n'
				+ entry.by.join(u", "_q),
			st::boxDividerLabel);
		AddText(
			box,
			content,
			(entry.text.isEmpty()
				? Phrase(SyncPhrase::HiddenMedia)
				: (entry.text.size() > kHiddenText)
				? (entry.text.left(kHiddenText) + QChar(0x2026))
				: entry.text),
			st::boxLabel);
	}
	if (const auto more = int(list.size()) - kHiddenShown; more > 0) {
		AddText(
			box,
			content,
			Phrase(SyncPhrase::HiddenMore).replace(
				u"{count}"_q,
				QString::number(more)),
			st::boxDividerLabel);
	}
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

void RemoveDevice(
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session,
		base::weak_ptr<Client> weak,
		const Device &device,
		std::optional<TimeId> since) {
	const auto client = weak.get();
	if (!client) {
		return;
	}
	client->remove(device.id, since, [=](Result result) {
		if (result == TGSYNC_OK) {
			show->showToast(Phrase(SyncPhrase::Removing));
			if (since) {
				show->show(Ui::MakeConfirmBox({
					.text = Value(SyncPhrase::EndSession),
					.confirmed = crl::guard(weak, [=](Fn<void()> close) {
						const auto client = weak.get();
						show->show(Box(TermsBox, session, client));
						close();
					}),
					.confirmText = Value(SyncPhrase::Terms),
					.cancelText = tr::lng_close(),
				}));
			}
		} else {
			show->show(Ui::MakeInformBox(Value((result == TGSYNC_TOO_YOUNG)
				? SyncPhrase::TooYoung
				: SyncPhrase::RemoveFailed)));
		}
	});
}

void ChooseStolen(
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session,
		base::weak_ptr<Client> weak,
		const Device &device) {
	const auto joined = TimeId(device.joined / 1000);
	show->show(Box([=](not_null<Ui::GenericBox*> choose) {
		const auto now = base::unixtime::now();
		Ui::ChooseDateTimeBox(choose, {
			.title = Value(SyncPhrase::StolenWhen),
			.submit = Value(SyncPhrase::Remove),
			.done = [=](TimeId since) {
				RemoveDevice(show, session, weak, device, since);
				choose->closeBox();
			},
			.min = [=] { return joined; },
			.time = std::max(now - kStolenDefault, joined),
			.max = [] { return base::unixtime::now(); },
			.description = rpl::single(
				Phrase(SyncPhrase::StolenAbout)
				+ '\n'
				+ Phrase(SyncPhrase::RemoveAnytime)),
		});
	}));
}

void RemoveBox(
		not_null<Ui::GenericBox*> box,
		not_null<Controller*> controller,
		not_null<Client*> client,
		const Device &device) {
	box->setTitle(rpl::single(DeviceTitle(device.session)));
	const auto content = box->verticalLayout();
	AddText(box, content, Phrase(SyncPhrase::RemoveAbout), st::boxLabel);
	const auto stolen = box->addRow(object_ptr<Ui::Checkbox>(
		box,
		Phrase(SyncPhrase::Stolen),
		false,
		st::defaultBoxCheckbox));
	Ui::AddSkip(content);
	AddText(
		box,
		content,
		Phrase(SyncPhrase::RemoveAnytime),
		st::boxDividerLabel);

	const auto weak = base::make_weak(client);
	const auto show = controller->uiShow();
	const auto session = &controller->session();
	box->addButton(Value(SyncPhrase::Remove), [=] {
		if (stolen->checked()) {
			ChooseStolen(show, session, weak, device);
		} else {
			RemoveDevice(show, session, weak, device, std::nullopt);
		}
		box->closeBox();
	}, st::attentionBoxButton);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void AddNotices(
		not_null<Ui::VerticalLayout*> container,
		const std::vector<Notice> &notices) {
	for (const auto &notice : notices) {
		Ui::AddSkip(container);
		Ui::AddDividerText(container, rpl::single(notice.text));
	}
}

// Settings > TGHub > Sync > Devices.
class DevicesSection final : public Settings::Section<DevicesSection> {
public:
	DevicesSection(QWidget *parent, not_null<Controller*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

};

DevicesSection::DevicesSection(
	QWidget *parent,
	not_null<Controller*> controller)
: Settings::Section<DevicesSection>(parent, controller) {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	const auto client = Lookup(&controller->session());
	const auto fill = [=](const std::vector<Device> &devices) {
		content->clear();
		Ui::AddSkip(content);
		// Those that are disconnected come last: what they had written can
		// still be undone, or from an earlier moment.
		auto sorted = devices;
		ranges::stable_sort(sorted, ranges::greater(), &Device::connected);
		for (const auto &device : sorted) {
			const auto button = Settings::AddButtonWithLabel(
				content,
				rpl::single(DeviceTitle(device.session)),
				((device.pending && device.connected)
					? Value(SyncPhrase::DeviceRemoving)
					: device.pending
					? Value(SyncPhrase::DeviceUndoing)
					: !device.connected
					? Value(SyncPhrase::DeviceRemoved)
					: device.current
					? Value(SyncPhrase::ThisDevice)
					: rpl::single(device.session.platform.simplified())),
				st::settingsButton,
				{ &st::menuIconDevices });
			if (device.current) {
				button->setAttribute(Qt::WA_TransparentForMouseEvents);
			} else {
				button->setClickedCallback([=] {
					if (device.connected) {
						controller->show(
							Box(RemoveBox, controller, client, device));
					} else {
						ChooseStolen(
							controller->uiShow(),
							&controller->session(),
							base::make_weak(client),
							device);
					}
				});
			}
			Ui::AddDividerText(content, rpl::single(
				PhraseWithTime(
					SyncPhrase::DeviceJoined,
					FormatDate(device.joined / 1000))
				+ '\n'
				+ PhraseWithTime(
					SyncPhrase::DeviceLogin,
					FormatDate(device.session.dateCreated))));
			Ui::AddSkip(content);
		}
		content->resizeToWidth(width());
	};
	if (client) {
		Refill<std::vector<Device>>(this, client, &View::devices, fill);
	}
	Ui::ResizeFitChild(this, content);
}

rpl::producer<QString> DevicesSection::title() {
	return Value(SyncPhrase::Devices);
}

// Settings > TGHub > Sync.
class SyncSection final : public Settings::Section<SyncSection> {
public:
	SyncSection(QWidget *parent, not_null<Controller*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	struct Shown {
		Stage stage = Stage::Off;
		bool refused = false;
		bool paused = false;
		int hidden = 0;
		QStringList hiddenBy;
		QString forked;
		std::vector<Notice> notices;

		friend inline bool operator==(const Shown&, const Shown&) = default;
	};

	void fill(const Shown &shown);
	void fillOff();
	void fillConnected();
	void addPaused();
	void addHidden(int count, const QStringList &by);
	void fillAgain(Stage stage);
	void addStatus();
	void addDisconnect();

	const not_null<Controller*> _controller;
	const not_null<Ui::VerticalLayout*> _content;
	Client * const _client = nullptr;

};

SyncSection::SyncSection(QWidget *parent, not_null<Controller*> controller)
: Settings::Section<SyncSection>(parent, controller)
, _controller(controller)
, _content(Ui::CreateChild<Ui::VerticalLayout>(this))
, _client(Lookup(&controller->session())) {
	if (_client) {
		Refill<Shown>(this, _client, [](const View &view) {
			return Shown{
				.stage = view.stage,
				.refused = view.refused && (view.stage != Stage::Off),
				.paused = view.cleanupPaused,
				.hidden = view.hidden,
				.hiddenBy = view.hiddenBy,
				.forked = ForkedDevice(view),
				.notices = view.notices,
			};
		}, [=](const Shown &shown) { fill(shown); });
		_client->requestUsage();
		_client->noticesSeen();
	}
	Ui::ResizeFitChild(this, _content);
}

rpl::producer<QString> SyncSection::title() {
	return Value(SyncPhrase::Title);
}

void SyncSection::fill(const Shown &shown) {
	_content->clear();
	if (shown.refused) {
		Ui::AddSkip(_content);
		Ui::AddDividerText(_content, Value(SyncPhrase::ProxyRefused));
	}
	if (const auto phrase = StagePhrase(shown.stage)) {
		Ui::AddSkip(_content);
		Ui::AddDividerText(_content, shown.forked.isEmpty()
			? Value(*phrase)
			: rpl::single(Phrase(SyncPhrase::LogFork).replace(
				u"{device}"_q,
				shown.forked)));
	}
	AddNotices(_content, shown.notices);
	Ui::AddSkip(_content);
	if (shown.paused) {
		addPaused();
	}
	if (shown.hidden) {
		addHidden(shown.hidden, shown.hiddenBy);
	}
	switch (shown.stage) {
	case Stage::Off: fillOff(); break;
	case Stage::Creating:
	case Stage::Joining: {
		addStatus();
		Settings::AddButtonWithIcon(
			_content,
			Value(SyncPhrase::Cancel),
			st::settingsAttentionButton
		)->setClickedCallback([=] { _client->leaveNow(); });
		Ui::AddSkip(_content);
		Ui::AddDividerText(_content, Value(SyncPhrase::CreateAbout));
	} break;
	case Stage::Connected: fillConnected(); break;
	case Stage::Leaving: {
		addStatus();
		Settings::AddButtonWithIcon(
			_content,
			Value(SyncPhrase::DisconnectNow),
			st::settingsAttentionButton
		)->setClickedCallback([=] { _client->leaveNow(); });
		Ui::AddSkip(_content);
		Ui::AddDividerText(_content, Value(SyncPhrase::DisconnectNowAbout));
	} break;
	case Stage::Dishonest: {
		addStatus();
		Settings::AddButtonWithIcon(
			_content,
			Value(SyncPhrase::TryAgain),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto client = _client;
			_controller->show(Ui::MakeConfirmBox({
				.text = Value(SyncPhrase::TryAgainSure),
				.confirmed = crl::guard(client, [=](Fn<void()> close) {
					client->resume();
					close();
				}),
				.confirmText = Value(SyncPhrase::TryAgain),
			}));
		});
		Settings::AddButtonWithIcon(
			_content,
			Value(SyncPhrase::Devices),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] { showOther(DevicesSection::Id()); });
		addDisconnect();
	} break;
	case Stage::Removed:
	case Stage::LogLost:
	case Stage::Damaged: fillAgain(shown.stage); break;
	}
	Ui::AddSkip(_content);
	_content->resizeToWidth(width());
}

void SyncSection::addStatus() {
	Settings::AddButtonWithLabel(
		_content,
		Value(SyncPhrase::Status),
		_client->value() | rpl::map(StatusText) | rpl::distinct_until_changed(),
		st::settingsButtonNoIcon
	)->setAttribute(Qt::WA_TransparentForMouseEvents);
}

void SyncSection::addDisconnect() {
	Settings::AddButtonWithIcon(
		_content,
		Value(SyncPhrase::Disconnect),
		st::settingsAttentionButton
	)->setClickedCallback([=] {
		const auto client = _client;
		_controller->show(Box(DisconnectBox, client));
	});
}

void SyncSection::fillOff() {
	Settings::AddButtonWithIcon(
		_content,
		Value(SyncPhrase::PasteLink),
		st::settingsButton,
		{ &st::menuIconLink }
	)->setClickedCallback([=] {
		const auto text = QGuiApplication::clipboard()->text().trimmed();
		if (ParseLink(text)) {
			ShowLinkBox(_controller, text);
		} else {
			_controller->showToast(Phrase(SyncPhrase::NoLink));
		}
	});
	Ui::AddSkip(_content);
	Ui::AddDividerText(_content, Value(SyncPhrase::PasteAbout));
	Ui::AddSkip(_content);
	Ui::AddDividerText(_content, Value(SyncPhrase::About));
}

// Sync has ended without the person: the terms may be of a stolen device.
void SyncSection::addPaused() {
	const auto client = _client;
	Ui::AddDividerText(
		_content,
		(Saving::Value(&_controller->session())
			| rpl::map([=, session = &_controller->session()] {
				return Phrase(SyncPhrase::CleanupPaused)
					+ '\n'
					+ TermsHereText(session);
			})));
	Ui::AddSkip(_content);
	Settings::AddButtonWithIcon(
		_content,
		Value(SyncPhrase::KeepTerms),
		st::settingsButtonNoIcon
	)->setClickedCallback([=] { client->confirmTerms(); });
	Settings::AddButtonWithIcon(
		_content,
		Value(SyncPhrase::ChangeTerms),
		st::settingsButtonNoIcon
	)->setClickedCallback([=] { showOther(MessageSavingId()); });
	Ui::AddSkip(_content);
	Ui::AddDivider(_content);
	Ui::AddSkip(_content);
}

// Also when this device isn't connected any more.
void SyncSection::addHidden(int count, const QStringList &by) {
	const auto client = _client;
	const auto text = Phrase(by.isEmpty()
		? SyncPhrase::HiddenCount
		: SyncPhrase::HiddenCountBy
	).replace(
		u"{count}"_q,
		QString::number(count)
	).replace(u"{names}"_q, by.join(u", "_q));
	Ui::AddDividerText(_content, rpl::single(text));
	Ui::AddSkip(_content);
	const auto addBox = [&](SyncPhrase phrase, auto method) {
		Settings::AddButtonWithIcon(
			_content,
			Value(phrase),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			_controller->show(
				Box(method, &_controller->session(), client));
		});
	};
	addBox(SyncPhrase::HiddenShow, HiddenBox);
	addBox(SyncPhrase::Terms, TermsBox);
	Settings::AddButtonWithIcon(
		_content,
		Value(SyncPhrase::TakeBack),
		st::settingsButtonNoIcon
	)->setClickedCallback([=] { client->takeBack(); });
	Settings::AddButtonWithIcon(
		_content,
		Value(SyncPhrase::DropHidden),
		st::settingsAttentionButton
	)->setClickedCallback([=] {
		_controller->show(Ui::MakeConfirmBox({
			.text = Value(SyncPhrase::DropHiddenSure),
			.confirmed = crl::guard(client, [=](Fn<void()> close) {
				client->dropHidden();
				close();
			}),
			.confirmText = Value(SyncPhrase::DropHidden),
			.confirmStyle = &st::attentionBoxButton,
		}));
	});
	Ui::AddSkip(_content);
	Ui::AddDivider(_content);
	Ui::AddSkip(_content);
}

void SyncSection::fillConnected() {
	addStatus();
	Settings::AddButtonWithLabel(
		_content,
		Value(SyncPhrase::Server),
		_client->value() | rpl::map(&View::address),
		st::settingsButtonNoIcon
	)->setAttribute(Qt::WA_TransparentForMouseEvents);
	Settings::AddButtonWithLabel(
		_content,
		Value(SyncPhrase::Used),
		_client->value() | rpl::map([](const View &view) {
			return view.used
				? Ui::FormatSizeText(int64(*view.used))
				: QString();
		}),
		st::settingsButtonNoIcon
	)->setAttribute(Qt::WA_TransparentForMouseEvents);
	Ui::AddSkip(_content);
	Ui::AddDivider(_content);
	Ui::AddSkip(_content);

	Settings::AddButtonWithIcon(
		_content,
		Value(SyncPhrase::ConnectDevice),
		st::settingsButton,
		{ &st::menuIconAdd }
	)->setClickedCallback([=] {
		_controller->show(Box(InviteBox, _controller, _client));
	});
	Settings::AddButtonWithLabel(
		_content,
		Value(SyncPhrase::Devices),
		_client->value() | rpl::map([](const View &view) {
			return QString::number(ranges::count(
				view.devices,
				true,
				&Device::connected));
		}),
		st::settingsButton,
		{ &st::menuIconDevices }
	)->setClickedCallback([=] {
		showOther(DevicesSection::Id());
	});
	Ui::AddSkip(_content);
	Ui::AddDivider(_content);
	Ui::AddSkip(_content);

	const auto addToggle = [&](
			SyncPhrase phrase,
			bool View::*field,
			Fn<void(bool)> toggled) {
		const auto button = _content->add(object_ptr<Ui::SettingsButton>(
			_content,
			Value(phrase),
			st::settingsButtonNoIcon));
		button->toggleOn(_client->value() | rpl::map(field));
		button->toggledChanges(
		) | rpl::on_next(std::move(toggled), button->lifetime());
	};
	const auto client = _client;
	addToggle(SyncPhrase::Uploads, &View::uploads, [=](bool enabled) {
		client->setUploads(enabled);
	});
	addToggle(SyncPhrase::Downloads, &View::downloads, [=](bool enabled) {
		client->setDownloads(enabled);
	});
	Ui::AddSkip(_content);
	Ui::AddDivider(_content);
	Ui::AddSkip(_content);
	addDisconnect();
}

void SyncSection::fillAgain(Stage stage) {
	const auto link = _client->server();
	if (link && _client->canCreateAgain() && (stage == Stage::Removed)) {
		Settings::AddButtonWithIcon(
			_content,
			Value(SyncPhrase::CreateAgain),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] { _client->create(*link); });
	}
	if (link) {
		Settings::AddButtonWithIcon(
			_content,
			Value(SyncPhrase::JoinAgain),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			_controller->show(Box(JoinBox, _controller, _client, *link));
		});
	}
	Settings::AddButtonWithIcon(
		_content,
		Value(SyncPhrase::PasteLink),
		st::settingsButtonNoIcon
	)->setClickedCallback([=] {
		const auto text = QGuiApplication::clipboard()->text().trimmed();
		if (ParseLink(text)) {
			ShowLinkBox(_controller, text);
		} else {
			_controller->showToast(Phrase(SyncPhrase::NoLink));
		}
	});
	addDisconnect();
}

} // namespace

Settings::Type SettingsId() {
	return SyncSection::Id();
}

rpl::producer<QString> ShortStatus(not_null<Main::Session*> session) {
	const auto client = Lookup(session);
	if (!client) {
		return rpl::single(QString());
	}
	return client->value() | rpl::map([](const View &view) {
		return (view.stage == Stage::Off) ? QString() : StatusText(view);
	}) | rpl::distinct_until_changed();
}

void ShowLinkBox(not_null<Controller*> controller, const QString &url) {
	const auto client = Lookup(&controller->session());
	const auto link = ParseLink(url);
	if (!client) {
		return;
	} else if (!link) {
		ShowInform(controller, SyncPhrase::BadLink);
		return;
	}
	switch (client->view().stage) {
	case Stage::Off:
	case Stage::Removed:
	case Stage::LogLost:
	case Stage::Damaged:
		controller->show(Box(ConnectBox, controller, client, *link));
		return;
	}
	if (client->canReplaceInvite(*link)) {
		controller->show(Ui::MakeConfirmBox({
			.text = Value(SyncPhrase::ReplaceInviteSure),
			.confirmed = crl::guard(client, [=](Fn<void()> close) {
				client->replaceInvite(*link);
				close();
			}),
			.confirmText = Value(SyncPhrase::ReplaceInvite),
		}));
		return;
	}
	ShowInform(controller, SyncPhrase::AlreadyConnected);
}

void TurnGhost(
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session,
		Fn<Ghost::Settings(Ghost::Settings)> change,
		const QString &option,
		Fn<void()> cancelled) {
	const auto weak = base::make_weak(session);
	const auto turn = [=](bool everywhere) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		const auto now = change(Ghost::Get(strong));
		if (const auto client = Lookup(strong)) {
			client->turnGhost(now, everywhere, option.isEmpty());
		} else {
			Ghost::Set(strong, now);
		}
	};
	const auto was = Ghost::Get(session);
	const auto off = was.options & ~change(was).options;
	const auto client = Lookup(session);
	if (!off || !show || !client || !client->othersConnected()) {
		turn(false);
		return;
	}
	show->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(option.isEmpty()
			? Phrase(SyncPhrase::GhostOffSure)
			: Phrase(SyncPhrase::GhostOptionOffSure).replace(
				u"{item}"_q,
				option)));
		box->setWidth(st::boxWideWidth);
		const auto answered = box->lifetime().make_state<bool>(false);
		const auto add = [&](SyncPhrase phrase, bool everywhere) {
			Settings::AddButtonWithIcon(
				box->verticalLayout(),
				Value(phrase),
				st::settingsButtonNoIcon
			)->setClickedCallback([=] {
				*answered = true;
				box->closeBox();
				turn(everywhere);
			});
		};
		add(SyncPhrase::GhostOffHere, false);
		add(SyncPhrase::GhostOffEverywhere, true);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		box->boxClosing() | rpl::on_next([=] {
			if (!*answered && cancelled) {
				cancelled();
			}
		}, box->lifetime());
	}));
}

} // namespace TGHub::Sync
