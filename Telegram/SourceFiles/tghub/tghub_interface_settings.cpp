/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_interface_settings.h"

#include "boxes/language_box.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "main/main_session.h"
#include "main/main_session_settings.h"
#include "settings/settings_common.h"
#include "spellcheck/spellcheck_types.h"
#include "tghub/tghub_interface.h"
#include "tghub/tghub_lang.h"
#include "ui/boxes/choose_language_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "lang/lang_keys.h"
#include "styles/style_edit_peer_members.h"
#include "styles/style_settings.h"

namespace TGHub::Interface {
namespace {

void StartSection(not_null<Ui::VerticalLayout*> container, Phrase title) {
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, Value(title));
}

void FinishSection(not_null<Ui::VerticalLayout*> container) {
	Ui::AddSkip(container);
	Ui::AddDivider(container);
}

void FinishSection(not_null<Ui::VerticalLayout*> container, Phrase about) {
	Ui::AddSkip(container);
	Ui::AddDividerText(container, Value(about));
}

void BindToggle(not_null<Ui::SettingsButton*> button, Option option) {
	button->toggleOn(Value(option));
	button->toggledChanges(
	) | rpl::filter([=](bool toggled) {
		return (toggled != Has(option));
	}) | rpl::on_next([=](bool toggled) {
		Set(option, toggled);
	}, button->lifetime());
}

void AddToggle(
		not_null<Ui::VerticalLayout*> container,
		Phrase title,
		Option option) {
	BindToggle(container->add(object_ptr<Ui::SettingsButton>(
		container,
		Value(title),
		st::settingsButtonNoIcon)), option);
}

// A row with the second line under the title.
[[nodiscard]] not_null<Ui::SettingsButton*> AddDetailedButton(
		not_null<Ui::VerticalLayout*> container,
		rpl::producer<QString> title,
		rpl::producer<QString> details,
		int rightSkip) {
	const auto &st = st::settingsNotificationType;
	const auto button = container->add(object_ptr<Ui::SettingsButton>(
		container,
		std::move(title),
		st));
	auto padding = st.padding;
	padding.setLeft(st::settingsButtonNoIcon.padding.left());
	padding.setRight(rightSkip);
	button->setPaddingOverride(padding);

	const auto label = Ui::CreateChild<Ui::FlatLabel>(
		button,
		st::settingsNotificationTypeDetails);
	label->show();
	label->setAttribute(Qt::WA_TransparentForMouseEvents);
	rpl::combine(
		button->sizeValue(),
		std::move(details)
	) | rpl::on_next([=](QSize size, const QString &text) {
		const auto available = std::max(
			size.width() - padding.left() - padding.right(),
			0);
		label->setText(label->st().style.font->elided(text, available));
		label->moveToLeft(
			padding.left(),
			size.height() - padding.bottom() - label->height());
	}, label->lifetime());
	return button;
}

void AddDetailedToggle(
		not_null<Ui::VerticalLayout*> container,
		Phrase title,
		rpl::producer<QString> details,
		Option option) {
	BindToggle(AddDetailedButton(
		container,
		Value(title),
		std::move(details),
		st::rightsButtonToggleWidth), option);
}

[[nodiscard]] Phrase PeerIdsPhrase(PeerIds value) {
	switch (value) {
	case PeerIds::Hidden: return Phrase::PeerIdsHidden;
	case PeerIds::TelegramApi: return Phrase::PeerIdsTelegramApi;
	case PeerIds::BotApi: return Phrase::PeerIdsBotApi;
	}
	Unexpected("Value in PeerIdsPhrase.");
}

[[nodiscard]] Phrase MenuPhrase(Option option) {
	switch (option) {
	case Option::MenuCopyPhoto: return Phrase::MenuCopyPhoto;
	case Option::MenuSave: return Phrase::MenuSave;
	case Option::MenuRepeat: return Phrase::MenuRepeat;
	case Option::MenuClear: return Phrase::MenuClear;
	case Option::MenuEditHistory: return Phrase::EditHistory;
	case Option::MenuReport: return Phrase::MenuReport;
	case Option::MenuDetails: return Phrase::MenuDetails;
	}
	Unexpected("Option in MenuPhrase.");
}

void AddPeerIds(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller) {
	Settings::AddButtonWithLabel(
		container,
		Value(Phrase::ShowPeerIds),
		ShownPeerIdsValue() | rpl::map([](PeerIds value) {
			return Text(PeerIdsPhrase(value));
		}),
		st::settingsButtonNoIcon
	)->setClickedCallback([=] {
		const auto options = std::vector<QString>{
			Text(Phrase::PeerIdsHidden),
			Text(Phrase::PeerIdsTelegramApi),
			Text(Phrase::PeerIdsBotApi),
		};
		controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
			.title = Value(Phrase::ShowPeerIds),
			.options = options,
			.initialSelection = int(ShownPeerIds()),
			.callback = [](int index) { SetShownPeerIds(PeerIds(index)); },
		}));
	});
}

// "Menu items N/7", a click on the row opens the list.
void AddMenuItems(not_null<Ui::VerticalLayout*> container) {
	const auto enabled = [] {
		return rpl::single(
			rpl::empty
		) | rpl::then(Changes() | rpl::to_empty);
	};
	auto title = rpl::combine(
		Value(Phrase::MenuItems),
		enabled()
	) | rpl::map([](const QString &text, const auto &) {
		return text
			+ ' '
			+ QString::number(ranges::count_if(kMenuOptions, Has))
			+ '/'
			+ QString::number(kMenuOptions.size());
	});
	auto details = rpl::combine(
		Value(Phrase::MenuItems),
		enabled()
	) | rpl::map([](const QString &, const auto &) {
		auto names = QStringList();
		for (const auto option : kMenuOptions) {
			if (Has(option)) {
				names.push_back(Text(MenuPhrase(option)));
			}
		}
		return names.join(u", "_q);
	});
	const auto button = AddDetailedButton(
		container,
		std::move(title),
		std::move(details),
		st::settingsButtonNoIcon.padding.right());

	const auto wrap = container->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			container,
			object_ptr<Ui::VerticalLayout>(container)));
	wrap->toggle(false, anim::type::instant);
	button->setClickedCallback([=] {
		wrap->toggle(!wrap->toggled(), anim::type::normal);
	});
	const auto inner = wrap->entity();
	for (const auto option : kMenuOptions) {
		const auto checkbox = inner->add(
			object_ptr<Ui::Checkbox>(
				inner,
				Value(MenuPhrase(option)),
				Has(option),
				st::settingsCheckbox),
			st::settingsCheckboxPadding);
		checkbox->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return (checked != Has(option));
		}) | rpl::on_next([=](bool checked) {
			Set(option, checked);
		}, checkbox->lifetime());
		Value(option) | rpl::on_next([=](bool value) {
			checkbox->setChecked(value);
		}, checkbox->lifetime());
	}
}

// The official choice "Move to main menu" of the archive.
void AddHideArchive(
		not_null<Ui::VerticalLayout*> container,
		not_null<Main::Session*> session) {
	const auto button = container->add(object_ptr<Ui::SettingsButton>(
		container,
		Value(Phrase::HideArchive),
		st::settingsButtonNoIcon));
	button->toggleOn(rpl::single(
		session->settings().archiveInMainMenu()
	) | rpl::then(session->settings().archiveInMainMenuChanges()));
	button->toggledChanges(
	) | rpl::filter([=](bool toggled) {
		return (toggled != session->settings().archiveInMainMenu());
	}) | rpl::on_next([=](bool toggled) {
		session->settings().setArchiveInMainMenu(toggled);
		session->saveSettingsDelayed();
	}, button->lifetime());
}

void AddTranslateTo(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller) {
	Settings::AddButtonWithLabel(
		container,
		Value(Phrase::TranslateTo),
		rpl::combine(
			Core::App().settings().tghubChosenTranslateTo(),
			Value(Phrase::TranslateToApp)
		) | rpl::map([](LanguageId id, const QString &app) {
			return id ? Ui::LanguageName(id) : app;
		}),
		st::settingsButtonNoIcon
	)->setClickedCallback([=] {
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			const auto save = [](LanguageId id) {
				Core::App().settings().setTranslateTo(id);
				Core::App().saveSettingsDelayed();
			};
			Ui::ChooseLanguageBox(
				box,
				Value(Phrase::TranslateTo),
				[=](const std::vector<LanguageId> &ids) {
					if (!ids.empty()) {
						save(ids.front());
					}
				},
				{ Core::App().settings().translateTo() },
				false,
				nullptr);
			box->addLeftButton(Value(Phrase::TranslateToApp), [=] {
				save(LanguageId());
				box->closeBox();
			});
		}));
	});
}

} // namespace

void SetupAppearance(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller) {
	StartSection(container, Phrase::SectionMessages);
	AddToggle(container, Phrase::NoTails, Option::NoTails);
	AddToggle(container, Phrase::NoSideShare, Option::NoSideShare);
	AddToggle(container, Phrase::ForwardsCount, Option::ForwardsCount);
	AddToggle(container, Phrase::OnlineDots, Option::OnlineDots);
	AddDetailedToggle(
		container,
		Phrase::PollResults,
		Value(Phrase::PollResultsAbout),
		Option::PollResults);
	FinishSection(container, Phrase::MessagesAbout);

	StartSection(container, Phrase::SectionNumbers);
	AddDetailedToggle(
		container,
		Phrase::Seconds,
		Value(Phrase::SecondsAbout),
		Option::Seconds);
	AddDetailedToggle(
		container,
		Phrase::ExactNumbers,
		Value(Phrase::ExactNumbersAbout),
		Option::ExactNumbers);
	AddDetailedToggle(
		container,
		Phrase::RelativeOnline,
		rpl::combine(
			Value(Option::RelativeOnline),
			Value(Phrase::RelativeOnlineOn),
			Value(Phrase::RelativeOnlineOff)
		) | rpl::map([](bool value, const QString &on, const QString &off) {
			return value ? on : off;
		}),
		Option::RelativeOnline);
	FinishSection(container);

	StartSection(container, Phrase::SectionProfile);
	AddPeerIds(container, controller);
	AddToggle(container, Phrase::HidePhone, Option::HidePhone);
	FinishSection(container, Phrase::ProfileAbout);
}

void SetupBehavior(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller) {
	StartSection(container, Phrase::SectionMenu);
	AddMenuItems(container);
	FinishSection(container);

	StartSection(container, Phrase::SectionArchive);
	AddHideArchive(container, &controller->session());
	FinishSection(container, Phrase::ArchiveAbout);

	StartSection(container, Phrase::SectionNotifications);
	AddDetailedToggle(
		container,
		Phrase::InstantNotifications,
		Value(Phrase::InstantNotificationsAbout),
		Option::InstantNotifications);
	FinishSection(container);

	StartSection(container, Phrase::SectionTranslation);
	AddTranslateTo(container, controller);
	Settings::AddButtonWithIcon(
		container,
		Value(Phrase::TranslationSettings),
		st::settingsButtonNoIcon
	)->setClickedCallback([=] {
		static auto Guard = base::binary_guard();
		Guard = LanguageBox::Show(controller);
	});
	Ui::AddSkip(container);
}

} // namespace TGHub::Interface
