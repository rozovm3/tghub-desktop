/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_settings.h"

#include "base/event_filter.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "main/main_session.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "settings/settings_common_session.h"
#include "settings/settings_notifications_common.h"
#include "tghub/tghub_app_icon.h"
#include "tghub/tghub_ghost.h"
#include "tghub/tghub_interface_settings.h"
#include "tghub/tghub_lang.h"
#include "tghub/tghub_message_history.h"
#include "tghub/tghub_saving.h"
#include "tghub/tghub_sync_core.h"
#include "tghub/tghub_sync_lang.h"
#include "tghub/tghub_sync_screen.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/text/format_values.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/wrap/padding_wrap.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/vertical_list.h"
#include "window/window_session_controller.h"
#include "lang/lang_keys.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_premium.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

namespace TGHub {
namespace {

using Ghost::Option;
using Ghost::Options;

// The corner radius of the icon tiles, as a fraction of their side.
constexpr auto kAppIconTileRadius = 0.22;

[[nodiscard]] Phrase OptionPhrase(Option option) {
	switch (option) {
	case Option::DontReadMessages: return Phrase::DontReadMessages;
	case Option::DontReadStories: return Phrase::DontReadStories;
	case Option::DontSendOnline: return Phrase::DontSendOnline;
	case Option::DontSendTyping: return Phrase::DontSendTyping;
	case Option::SendOfflineAfterOnline:
		return Phrase::SendOfflineAfterOnline;
	}
	Unexpected("Option in TGHub::OptionPhrase.");
}

[[nodiscard]] int CountEnabled(Options options) {
	return int(ranges::count_if(Ghost::kAllOptions, [&](Option option) {
		return (options & option) != 0;
	}));
}

[[nodiscard]] QString LockedSuffix() {
	return QString::fromUtf8(" \xF0\x9F\x94\x92"); // U+1F512 LOCK
}

// Changes one setting of the account, keeping the others as stored.
void Update(
		not_null<Main::Session*> session,
		Fn<void(Ghost::Settings&)> change) {
	auto settings = Ghost::Get(session);
	change(settings);
	Ghost::Set(session, settings);
}

// A switch row for one of the yes / no settings, with its explanation.
// Turning it on turns "exclusive", if given, off.
void AddToggle(
		not_null<Ui::VerticalLayout*> container,
		not_null<Main::Session*> session,
		not_null<rpl::variable<Ghost::Settings>*> settings,
		Phrase title,
		Phrase about,
		bool Ghost::Settings::*field,
		bool Ghost::Settings::*exclusive = nullptr) {
	Ui::AddSkip(container);
	const auto button = container->add(object_ptr<Ui::SettingsButton>(
		container,
		Value(title),
		st::settingsButtonNoIcon));
	button->toggleOn(settings->value(
	) | rpl::map([=](const Ghost::Settings &value) {
		return value.*field;
	}));
	button->toggledChanges(
	) | rpl::filter([=](bool toggled) {
		return (toggled != (settings->current().*field));
	}) | rpl::on_next([=](bool toggled) {
		Update(session, [&](Ghost::Settings &value) {
			value.*field = toggled;
			if (toggled && exclusive) {
				value.*exclusive = false;
			}
		});
	}, button->lifetime());
	Ui::AddSkip(container);
	Ui::AddDividerText(container, Value(about));
}

// "Ghost Mode N/5": the switch turns all options that aren't locked on or
// off, a click on the row opens the options, as in AyuGram for Android.
// A right click on an option locks it.
void SetupGhostMode(
		not_null<Ui::VerticalLayout*> container,
		std::shared_ptr<Ui::Show> show,
		not_null<Main::Session*> session,
		not_null<rpl::variable<Ghost::Settings>*> settings) {
	Ui::AddSkip(container);

	auto title = rpl::combine(
		Value(Phrase::GhostMode),
		settings->value()
	) | rpl::map([](const QString &text, const Ghost::Settings &value) {
		return text
			+ ' '
			+ QString::number(CountEnabled(value.options))
			+ '/'
			+ QString::number(Ghost::kAllOptions.size());
	});
	auto details = rpl::combine(
		Value(Phrase::GhostMode),
		settings->value()
	) | rpl::map([](const QString &, const Ghost::Settings &value) {
		auto names = QStringList();
		for (const auto option : Ghost::kAllOptions) {
			if (value.options & option) {
				names.push_back(Text(OptionPhrase(option)));
			}
		}
		return names.join(u", "_q);
	});
	const auto [button, toggle, checkView] = Settings::SetupSplitToggle(
		container,
		std::move(title),
		&st::menuIconStealth,
		settings->current().active(),
		std::move(details));

	const auto wrap = container->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			container,
			object_ptr<Ui::VerticalLayout>(container)));
	wrap->toggle(false, anim::type::instant);
	button->setClickedCallback([=] {
		wrap->toggle(!wrap->toggled(), anim::type::normal);
	});
	toggle->setClickedCallback([=] {
		const auto enabled = !Ghost::Get(session).active();
		Sync::TurnGhost(show, session, [=](Ghost::Settings value) {
			return value.withGhostMode(enabled);
		});
	});
	settings->value(
	) | rpl::on_next([=](const Ghost::Settings &value) {
		checkView->setChecked(value.active(), anim::type::normal);
	}, toggle->lifetime());

	const auto inner = wrap->entity();
	for (const auto option : Ghost::kAllOptions) {
		auto text = rpl::producer<QString>(rpl::combine(
			Value(OptionPhrase(option)),
			settings->value()
		) | rpl::map([=](const QString &text, const Ghost::Settings &value) {
			return (value.locked & option) ? (text + LockedSuffix()) : text;
		}));
		const auto checkbox = inner->add(
			object_ptr<Ui::Checkbox>(
				inner,
				std::move(text),
				(settings->current().options & option) != 0,
				st::settingsCheckbox),
			st::settingsCheckboxPadding);
		checkbox->checkedChanges(
		) | rpl::filter([=](bool checked) {
			// Not when the box only follows what is stored.
			const auto stored = Ghost::Get(session).options & option;
			return (checked != (stored != 0));
		}) | rpl::on_next([=](bool checked) {
			Sync::TurnGhost(show, session, [=](Ghost::Settings value) {
				if (checked) {
					value.options |= option;
				} else {
					value.options &= ~Options(option);
				}
				return value;
			}, Text(OptionPhrase(option)), crl::guard(checkbox, [=] {
				const auto stored = Ghost::Get(session).options & option;
				checkbox->setChecked(stored != 0);
			}));
		}, checkbox->lifetime());
		settings->changes(
		) | rpl::on_next([=](const Ghost::Settings &value) {
			checkbox->setChecked((value.options & option) != 0);
		}, checkbox->lifetime());
		base::install_event_filter(checkbox, [=](not_null<QEvent*> e) {
			if (e->type() != QEvent::ContextMenu) {
				return base::EventFilterResult::Continue;
			}
			Update(session, [&](Ghost::Settings &value) {
				if (value.locked & option) {
					value.locked &= ~Options(option);
				} else {
					value.locked |= option;
				}
			});
			return base::EventFilterResult::Cancel;
		});
	}

	Ui::AddSkip(container);
	auto about = rpl::producer<QString>(rpl::combine(
		Value(Phrase::LockHint),
		Value(Phrase::GhostModeAbout)
	) | rpl::map([](const QString &hint, const QString &about) {
		return hint + u"\n\n"_q + about;
	}));
	Ui::AddDividerText(container, std::move(about));

	AddToggle(
		container,
		session,
		settings,
		Phrase::ReadAfterAction,
		Phrase::ReadAfterActionAbout,
		&Ghost::Settings::readAfterAction,
		// As in AyuGram: reading the chat at the moment of sending would
		// show what the delay hides.
		&Ghost::Settings::useScheduledMessages);
	AddToggle(
		container,
		session,
		settings,
		Phrase::UseScheduledMessages,
		Phrase::UseScheduledMessagesAbout,
		&Ghost::Settings::useScheduledMessages,
		&Ghost::Settings::readAfterAction);

	using Ghost::SendWithoutSound;
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, Value(Phrase::SendWithoutSound));
	const auto group = std::make_shared<Ui::RadioenumGroup<SendWithoutSound>>(
		settings->current().sendWithoutSound);
	const auto addRadio = [&](SendWithoutSound value, Phrase phrase) {
		container->add(
			object_ptr<Ui::Radioenum<SendWithoutSound>>(
				container,
				group,
				value,
				Text(phrase),
				st::settingsSendType),
			st::settingsSendTypePadding);
	};
	addRadio(SendWithoutSound::Never, Phrase::SendWithoutSoundNever);
	addRadio(
		SendWithoutSound::InGhostMode,
		Phrase::SendWithoutSoundInGhostMode);
	addRadio(SendWithoutSound::Always, Phrase::SendWithoutSoundAlways);
	group->setChangedCallback([=](SendWithoutSound value) {
		Update(session, [&](Ghost::Settings &now) {
			now.sendWithoutSound = value;
		});
	});
	settings->changes(
	) | rpl::on_next([=](const Ghost::Settings &value) {
		group->setValue(value.sendWithoutSound);
	}, container->lifetime());
	Ui::AddSkip(container);
	Ui::AddDivider(container);

	AddToggle(
		container,
		session,
		settings,
		Phrase::SuggestForStories,
		Phrase::SuggestForStoriesAbout,
		&Ghost::Settings::suggestForStories);
}

// The tile of an icon in the app icon choice, framed when chosen.
class AppIconCheck final : public Ui::AbstractCheckView {
public:
	explicit AppIconCheck(AppIcon icon);

	QSize getSize() const override;
	void paint(QPainter &p, int left, int top, int outerWidth) override;
	QImage prepareRippleMask() const override;
	bool checkRippleStartPosition(QPoint position) const override;

private:
	void checkedChangedHook(anim::type animated) override;

	const AppIcon _icon;

};

AppIconCheck::AppIconCheck(AppIcon icon)
: AbstractCheckView(st::defaultRadio.duration, false, nullptr)
, _icon(icon) {
}

QSize AppIconCheck::getSize() const {
	return st::settingsThemePreviewSize;
}

void AppIconCheck::paint(QPainter &p, int left, int top, int outerWidth) {
	auto hq = PainterHighQualityEnabler(p);
	const auto size = getSize();
	const auto side = std::min(size.width(), size.height());
	const auto frame = QRect(
		left + (size.width() - side) / 2,
		top + (size.height() - side) / 2,
		side,
		side);
	const auto line = st::settingsThemeOutlineWidth;
	const auto inset = 2 * line;
	const auto tile = frame.marginsRemoved({ inset, inset, inset, inset });
	p.drawImage(tile, AppIconImage(_icon, true));

	const auto toggled = currentAnimationValue();
	if (toggled <= 0.) {
		return;
	}
	const auto half = line / 2.;
	auto pen = QPen(st::defaultRadio.toggledFg);
	pen.setWidthF(line);
	p.setPen(pen);
	p.setBrush(Qt::NoBrush);
	p.setOpacity(toggled);
	const auto radius = tile.width() * kAppIconTileRadius + inset - half;
	p.drawRoundedRect(
		QRectF(frame).adjusted(half, half, -half, -half),
		radius,
		radius);
	p.setOpacity(1.);
}

QImage AppIconCheck::prepareRippleMask() const {
	return QImage();
}

bool AppIconCheck::checkRippleStartPosition(QPoint position) const {
	return false;
}

void AppIconCheck::checkedChangedHook(anim::type animated) {
}

[[nodiscard]] Phrase AppIconPhrase(AppIcon icon) {
	switch (icon) {
	case AppIcon::Default: return Phrase::AppIconDefault;
	case AppIcon::Streaks: return Phrase::AppIconStreaks;
	}
	Unexpected("AppIcon in TGHub::AppIconPhrase.");
}

// "App icon": the icons side by side, as the default themes in Settings.
void SetupAppIcon(not_null<Ui::VerticalLayout*> container) {
	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, Value(Phrase::AppIcon));

	const auto block = container->add(
		object_ptr<Ui::FixedHeightWidget>(container));
	const auto group = std::make_shared<Ui::RadioenumGroup<AppIcon>>(
		CurrentAppIcon());
	auto buttons = std::vector<not_null<Ui::Radioenum<AppIcon>*>>();
	for (const auto icon : kAppIcons) {
		const auto button = Ui::CreateChild<Ui::Radioenum<AppIcon>>(
			block,
			group,
			icon,
			QString(),
			st::settingsTheme,
			std::make_unique<AppIconCheck>(icon));
		button->setAllowTextLines(2);
		Value(
			AppIconPhrase(icon)
		) | rpl::on_next([=](const QString &text) {
			button->setText(text);
			button->resizeToWidth(st::settingsThemePreviewSize.width());
		}, button->lifetime());
		button->setCheckAlignment(style::al_top);
		buttons.push_back(button);
	}
	const auto padding = st::settingsButtonNoIcon.padding;
	auto left = padding.left();
	auto height = 0;
	for (const auto button : buttons) {
		button->moveToLeft(left, 0);
		left += button->width() + padding.left();
		height = std::max(height, button->height());
	}
	block->resize(block->width(), height);

	group->setChangedCallback([](AppIcon icon) {
		SetAppIcon(icon);
	});
	AppIconValue(
	) | rpl::on_next([=](AppIcon icon) {
		group->setValue(icon);
	}, block->lifetime());

	Ui::AddSkip(container);
	Ui::AddDividerText(container, Value(Phrase::AppIconAbout));
}

// Changes one "Message saving" setting of the account.
void UpdateSaving(
		not_null<Main::Session*> session,
		Fn<void(Saving::Settings&)> change) {
	auto settings = Saving::Get(session);
	change(settings);
	Saving::Set(session, settings);
}

void FlipFlag(
		not_null<Main::Session*> session,
		Saving::Flag flag,
		bool on) {
	UpdateSaving(session, [&](Saving::Settings &value) {
		if (on) {
			value.flags |= flag;
		} else {
			value.flags &= ~Saving::Flags(flag);
		}
	});
}

struct SavingOption {
	Phrase phrase;
	Saving::Flag flag;
};

// A switch that opens the chat types it applies to, as "Ghost Mode" does.
void AddSavingExpandable(
		not_null<Ui::VerticalLayout*> container,
		not_null<Main::Session*> session,
		not_null<rpl::variable<Saving::Settings>*> settings,
		Phrase title,
		const style::icon *icon,
		Saving::Flag main,
		std::vector<SavingOption> options) {
	auto details = rpl::combine(
		Value(title),
		settings->value()
	) | rpl::map([=](const QString &, const Saving::Settings &value) {
		auto names = QStringList();
		for (const auto &option : options) {
			if (value.flags & option.flag) {
				names.push_back(Text(option.phrase));
			}
		}
		return names.join(u", "_q);
	});
	const auto [button, toggle, checkView] = Settings::SetupSplitToggle(
		container,
		Value(title),
		icon,
		(settings->current().flags & main) != 0,
		std::move(details));

	const auto wrap = container->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			container,
			object_ptr<Ui::VerticalLayout>(container)));
	wrap->toggle(false, anim::type::instant);
	button->setClickedCallback([=] {
		wrap->toggle(!wrap->toggled(), anim::type::normal);
	});
	toggle->setClickedCallback([=] {
		FlipFlag(session, main, !(settings->current().flags & main));
	});
	settings->value(
	) | rpl::on_next([=](const Saving::Settings &value) {
		checkView->setChecked((value.flags & main) != 0, anim::type::normal);
	}, toggle->lifetime());

	const auto inner = wrap->entity();
	for (const auto &option : options) {
		const auto flag = option.flag;
		const auto checkbox = inner->add(
			object_ptr<Ui::Checkbox>(
				inner,
				Value(option.phrase),
				(settings->current().flags & flag) != 0,
				st::settingsCheckbox),
			st::settingsCheckboxPadding);
		checkbox->checkedChanges(
		) | rpl::filter([=](bool checked) {
			return checked != ((settings->current().flags & flag) != 0);
		}) | rpl::on_next([=](bool checked) {
			FlipFlag(session, flag, checked);
		}, checkbox->lifetime());
		settings->changes(
		) | rpl::on_next([=](const Saving::Settings &value) {
			checkbox->setChecked((value.flags & flag) != 0);
		}, checkbox->lifetime());
	}
}

void AddSavingToggle(
		not_null<Ui::VerticalLayout*> container,
		not_null<Main::Session*> session,
		not_null<rpl::variable<Saving::Settings>*> settings,
		Phrase title,
		Saving::Flag flag) {
	const auto button = container->add(object_ptr<Ui::SettingsButton>(
		container,
		Value(title),
		st::settingsButtonNoIcon));
	button->toggleOn(settings->value(
	) | rpl::map([=](const Saving::Settings &value) {
		return (value.flags & flag) != 0;
	}));
	button->toggledChanges(
	) | rpl::filter([=](bool toggled) {
		return toggled != ((settings->current().flags & flag) != 0);
	}) | rpl::on_next([=](bool toggled) {
		FlipFlag(session, flag, toggled);
	}, button->lifetime());
}

[[nodiscard]] std::vector<QString> DeletedLabelChoices() {
	return {
		QString::fromUtf8("\xF0\x9F\xA7\xB9"), // Broom.
		QString::fromUtf8("\xF0\x9F\x97\x91"), // Wastebasket.
		QString::fromUtf8("\xE2\x9C\x96"), // Heavy multiplication X.
		// Eye in speech bubble.
		QString::fromUtf8("\xF0\x9F\x91\x81\xE2\x80\x8D\xF0\x9F\x97\xA8"),
	};
}

[[nodiscard]] QString LabelText(const QString &label, Phrase empty) {
	return label.isEmpty() ? Text(empty) : label;
}

// "None", the emoji and a field for any other text.
void DeletedLabelBox(
		not_null<Ui::GenericBox*> box,
		not_null<Main::Session*> session) {
	box->setTitle(Value(Phrase::DeletedLabel));
	const auto current = Saving::Get(session).deletedLabel;
	const auto choices = DeletedLabelChoices();
	const auto custom = int(choices.size()) + 1;
	const auto selected = current.isEmpty()
		? 0
		: ranges::contains(choices, current)
		? (int(ranges::find(choices, current) - begin(choices)) + 1)
		: custom;
	const auto group = std::make_shared<Ui::RadiobuttonGroup>(selected);
	const auto add = [&](int value, const QString &text) {
		box->addRow(
			object_ptr<Ui::Radiobutton>(
				box,
				group,
				value,
				text,
				st::defaultBoxCheckbox),
			st::settingsSendTypePadding);
	};
	add(0, Text(Phrase::LabelNone));
	for (auto i = 0; i != int(choices.size()); ++i) {
		add(i + 1, choices[i]);
	}
	add(custom, Text(Phrase::LabelCustom));
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		Value(Phrase::LabelCustom),
		(selected == custom) ? current : QString()));
	field->changes() | rpl::on_next([=] {
		group->setValue(custom);
	}, field->lifetime());
	box->addButton(tr::lng_settings_save(), [=] {
		const auto value = group->current();
		const auto label = (value == 0)
			? QString()
			: (value == custom)
			? field->getLastText().trimmed()
			: choices[value - 1];
		UpdateSaving(session, [&](Saving::Settings &now) {
			now.deletedLabel = label;
		});
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

// Any text in place of "edited", empty for Telegram's own.
void EditedLabelBox(
		not_null<Ui::GenericBox*> box,
		not_null<Main::Session*> session) {
	box->setTitle(Value(Phrase::EditedLabel));
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		Value(Phrase::LabelDefault),
		Saving::Get(session).editedLabel));
	box->setFocusCallback([=] { field->setFocusFast(); });
	box->addButton(tr::lng_settings_save(), [=] {
		const auto label = field->getLastText().trimmed();
		UpdateSaving(session, [&](Saving::Settings &now) {
			now.editedLabel = label;
		});
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

[[nodiscard]] Phrase RetentionPhrase(int days) {
	switch (days) {
	case 0: return Phrase::KeepForever;
	case 365: return Phrase::KeepYear;
	case 90: return Phrase::KeepMonths;
	case 30: return Phrase::KeepMonth;
	case 7: return Phrase::KeepWeek;
	}
	return Phrase::KeepForever;
}

[[nodiscard]] Phrase KindPhrase(Saving::Kind kind) {
	switch (kind) {
	case Saving::Kind::Private: return Phrase::ChatsPrivate;
	case Saving::Kind::Groups: return Phrase::ChatsGroups;
	case Saving::Kind::Channels: return Phrase::ChatsChannels;
	}
	Unexpected("Kind in TGHub::KindPhrase.");
}

void SetupMessageSaving(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller,
		Fn<void()> showUsage) {
	using Flag = Saving::Flag;
	const auto session = &controller->session();
	const auto settings = container->lifetime().make_state<
		rpl::variable<Saving::Settings>
	>(Saving::Value(session));

	Ui::AddSkip(container);
	AddSavingExpandable(
		container,
		session,
		settings,
		Phrase::SaveDeleted,
		&st::menuIconDelete,
		Flag::Deleted,
		{
			{ Phrase::ChatsPrivate, Flag::DeletedPrivate },
			{ Phrase::ChatsGroups, Flag::DeletedGroups },
			{ Phrase::ChatsChannels, Flag::DeletedChannels },
		});
	AddSavingExpandable(
		container,
		session,
		settings,
		Phrase::SaveEdits,
		&st::menuIconEdit,
		Flag::Edits,
		{
			{ Phrase::ChatsPrivate, Flag::EditsPrivate },
			{ Phrase::ChatsGroups, Flag::EditsGroups },
			{ Phrase::ChatsChannels, Flag::EditsChannels },
		});
	AddSavingExpandable(
		container,
		session,
		settings,
		Phrase::SaveMedia,
		&st::menuIconPhoto,
		Flag::Media,
		{
			{ Phrase::ChatsPrivate, Flag::MediaPrivate },
			{ Phrase::PrivateGroups, Flag::MediaPrivateGroups },
			{ Phrase::PublicGroups, Flag::MediaPublicGroups },
			{ Phrase::PrivateChannels, Flag::MediaPrivateChannels },
			{ Phrase::PublicChannels, Flag::MediaPublicChannels },
		});
	Ui::AddSkip(container);
	Ui::AddDividerText(container, Value(Phrase::SavingAbout));

	Ui::AddSkip(container);
	AddSavingToggle(
		container,
		session,
		settings,
		Phrase::SaveFormatting,
		Flag::Formatting);
	AddSavingToggle(
		container,
		session,
		settings,
		Phrase::SaveReactions,
		Flag::Reactions);
	AddSavingToggle(
		container,
		session,
		settings,
		Phrase::SaveInBots,
		Flag::Bots);
	Ui::AddSkip(container);
	Ui::AddDivider(container);

	Ui::AddSkip(container);
	AddSavingToggle(
		container,
		session,
		settings,
		Phrase::UseIcons,
		Flag::Icons);

	// The labels show without the icons only.
	const auto labels = container->add(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			container,
			object_ptr<Ui::VerticalLayout>(container)));
	labels->toggleOn(settings->value(
	) | rpl::map([](const Saving::Settings &value) {
		return !(value.flags & Flag::Icons);
	}));
	labels->finishAnimating();
	Settings::AddButtonWithLabel(
		labels->entity(),
		Value(Phrase::DeletedLabel),
		settings->value() | rpl::map([](const Saving::Settings &value) {
			return LabelText(value.deletedLabel, Phrase::LabelNone);
		}),
		st::settingsButtonNoIcon
	)->setClickedCallback([=] {
		controller->show(Box(DeletedLabelBox, session));
	});
	Settings::AddButtonWithLabel(
		labels->entity(),
		Value(Phrase::EditedLabel),
		settings->value() | rpl::map([](const Saving::Settings &value) {
			return LabelText(value.editedLabel, Phrase::LabelDefault);
		}),
		st::settingsButtonNoIcon
	)->setClickedCallback([=] {
		controller->show(Box(EditedLabelBox, session));
	});
	AddSavingToggle(
		container,
		session,
		settings,
		Phrase::Translucent,
		Flag::Translucent);
	Ui::AddSkip(container);
	Ui::AddDivider(container);

	Ui::AddSkip(container);
	Ui::AddSubsectionTitle(container, Value(Phrase::KeepSaved));
	for (const auto kind : Saving::kKinds) {
		Settings::AddButtonWithLabel(
			container,
			Value(KindPhrase(kind)),
			settings->value() | rpl::map([=](const Saving::Settings &value) {
				return Text(RetentionPhrase(value.retention(kind)));
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto choices = std::vector<int>(Saving::kRetentionChoices);
			auto options = std::vector<QString>();
			for (const auto days : choices) {
				options.push_back(Text(RetentionPhrase(days)));
			}
			const auto current = settings->current().retention(kind);
			const auto selected = int(
				ranges::find(choices, current) - begin(choices));
			controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
				.title = Value(Phrase::KeepSaved),
				.options = options,
				.initialSelection = std::min(selected, int(choices.size()) - 1),
				.callback = [=](int index) {
					UpdateSaving(session, [&](Saving::Settings &now) {
						now.setRetention(kind, choices[index]);
					});
				},
			}));
		});
	}
	Ui::AddSkip(container);
	Ui::AddDividerText(container, Value(Phrase::KeepAbout));

	Ui::AddSkip(container);
	Settings::AddButtonWithIcon(
		container,
		Value(Phrase::StorageUsage),
		st::settingsButton,
		{ &st::menuIconStorage }
	)->setClickedCallback(showUsage);
	Ui::AddSkip(container);
}

using MessageHistory::ChatUsage;
using MessageHistory::UsageKind;
using MessageHistory::kUsageKindCount;

using UsageSizes = std::array<int64, kUsageKindCount>;

[[nodiscard]] Phrase UsagePhrase(UsageKind kind) {
	switch (kind) {
	case UsageKind::Photo: return Phrase::UsagePhotos;
	case UsageKind::Video: return Phrase::UsageVideos;
	case UsageKind::File: return Phrase::UsageFiles;
	case UsageKind::Voice: return Phrase::UsageVoice;
	case UsageKind::Music: return Phrase::UsageMusic;
	case UsageKind::Gif: return Phrase::UsageGifs;
	case UsageKind::Text: return Phrase::UsageText;
	}
	Unexpected("Kind in UsagePhrase.");
}

[[nodiscard]] const style::color &UsageColor(UsageKind kind) {
	switch (kind) {
	case UsageKind::Photo: return st::historyPeer1NameFg;
	case UsageKind::Video: return st::historyPeer2NameFg;
	case UsageKind::File: return st::historyPeer3NameFg;
	case UsageKind::Voice: return st::historyPeer4NameFg;
	case UsageKind::Music: return st::historyPeer5NameFg;
	case UsageKind::Gif: return st::historyPeer6NameFg;
	case UsageKind::Text: return st::historyPeer7NameFg;
	}
	Unexpected("Kind in UsageColor.");
}

[[nodiscard]] int64 UsageTotal(const UsageSizes &sizes) {
	auto result = int64();
	for (const auto size : sizes) {
		result += size;
	}
	return result;
}

void AddUsageBar(
		not_null<Ui::VerticalLayout*> container,
		const UsageSizes &sizes) {
	const auto radius = st::premiumLineRadius;
	const auto bar = container->add(
		object_ptr<Ui::FixedHeightWidget>(container, radius * 2),
		st::boxRowPadding);
	bar->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(bar);
		auto hq = PainterHighQualityEnabler(p);
		const auto total = UsageTotal(sizes);
		const auto width = bar->width();
		auto path = QPainterPath();
		path.addRoundedRect(bar->rect(), radius, radius);
		p.setClipPath(path);
		auto left = 0.;
		for (auto i = 0; i != kUsageKindCount; ++i) {
			if (!sizes[i] || !total) {
				continue;
			}
			const auto part = width * double(sizes[i]) / total;
			p.fillRect(
				QRectF(left, 0, part, bar->height()),
				UsageColor(UsageKind(i)));
			left += part;
		}
	}, bar->lifetime());
}

// The kinds with their sizes as checkboxes, each with its color.
[[nodiscard]] Fn<std::vector<UsageKind>()> AddUsageKinds(
		not_null<Ui::VerticalLayout*> container,
		const UsageSizes &sizes) {
	auto checks = std::vector<std::pair<UsageKind, Ui::Checkbox*>>();
	const auto diameter = st::premiumLineRadius * 2;
	for (auto i = 0; i != kUsageKindCount; ++i) {
		if (!sizes[i]) {
			continue;
		}
		const auto kind = UsageKind(i);
		const auto checkbox = container->add(
			object_ptr<Ui::Checkbox>(
				container,
				Text(UsagePhrase(kind))
					+ QString::fromUtf8(" \xE2\x80\x94 ")
					+ Ui::FormatSizeText(sizes[i]),
				true,
				st::settingsCheckbox),
			st::settingsCheckboxPadding);
		const auto dot = Ui::CreateChild<Ui::RpWidget>(checkbox);
		dot->setAttribute(Qt::WA_TransparentForMouseEvents);
		dot->resize(diameter, diameter);
		checkbox->sizeValue() | rpl::on_next([=](QSize size) {
			dot->moveToRight(0, (size.height() - diameter) / 2, size.width());
		}, dot->lifetime());
		dot->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(dot);
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(UsageColor(kind));
			p.drawEllipse(dot->rect());
		}, dot->lifetime());
		checks.emplace_back(kind, checkbox);
	}
	return [=] {
		auto result = std::vector<UsageKind>();
		for (const auto &[kind, checkbox] : checks) {
			if (checkbox->checked()) {
				result.push_back(kind);
			}
		}
		return result;
	};
}

void ConfirmClearUsage(
		not_null<Window::SessionController*> controller,
		PeerId peer,
		std::vector<UsageKind> kinds,
		Fn<void()> done) {
	if (kinds.empty()) {
		return;
	}
	const auto session = &controller->session();
	const auto show = controller->uiShow();
	MessageHistory::ConfirmErase(
		show,
		session,
		Value(Phrase::ClearSelectedSure),
		Value(Phrase::ClearSelected),
		[=](bool everywhere) {
			if (!MessageHistory::ClearUsage(
					session,
					peer,
					kinds,
					everywhere)) {
				show->showToast(Text(Phrase::SavedUnread));
			}
			done();
		});
}

void ChatUsageBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		const ChatUsage &usage,
		Fn<void()> refresh) {
	const auto peer = controller->session().data().peer(usage.peer);
	box->setTitle(rpl::single(peer->name()));
	const auto content = box->verticalLayout();
	Ui::AddSkip(content);
	AddUsageBar(content, usage.sizes);
	Ui::AddSkip(content);
	const auto selected = AddUsageKinds(content, usage.sizes);
	const auto weak = QPointer<Ui::GenericBox>(box.get());
	box->addButton(Value(Phrase::ClearSelected), [=] {
		ConfirmClearUsage(controller, usage.peer, selected(), [=] {
			if (weak) {
				weak->closeBox();
			}
			refresh();
		});
	}, st::attentionBoxButton);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void SetupStorageUsage(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	const auto inner = container->add(
		object_ptr<Ui::VerticalLayout>(container));
	const auto refill = std::make_shared<Fn<void()>>();
	const auto refresh = [=] {
		crl::on_main(inner, [=] { (*refill)(); });
	};
	// The tab chosen stays when the screen is filled again.
	const auto tab = std::make_shared<std::optional<int>>();
	*refill = [=] {
		inner->clear();
		const auto usage = MessageHistory::CollectUsage(session);
		auto sizes = UsageSizes();
		for (const auto &chat : usage) {
			for (auto i = 0; i != kUsageKindCount; ++i) {
				sizes[i] += chat.sizes[i];
			}
		}
		const auto total = UsageTotal(sizes);

		Ui::AddSkip(inner);
		Ui::AddSubsectionTitle(
			inner,
			rpl::single(Text(Phrase::UsageTotal)
				+ u": "_q
				+ Ui::FormatSizeText(total)));
		if (!total) {
			Ui::AddDividerText(inner, Value(Phrase::UsageEmpty));
			return;
		}
		AddUsageBar(inner, sizes);
		Ui::AddSkip(inner);
		const auto selected = AddUsageKinds(inner, sizes);
		Settings::AddButtonWithIcon(
			inner,
			Value(Phrase::ClearSelected),
			st::settingsAttentionButton
		)->setClickedCallback([=] {
			ConfirmClearUsage(controller, PeerId(), selected(), refresh);
		});
		Ui::AddSkip(inner);
		Ui::AddDividerText(inner, Value(Phrase::UsageAbout));

		// Tabs "Private chats / Groups / Channels", the chats of the chosen
		// kind below, by size.
		const auto kinds = std::vector<Saving::Kind>(
			std::begin(Saving::kKinds),
			std::end(Saving::kKinds));
		if (!*tab) {
			const auto i = ranges::find_if(kinds, [&](Saving::Kind kind) {
				return ranges::contains(usage, kind, &ChatUsage::kind);
			});
			*tab = (i != end(kinds)) ? int(i - begin(kinds)) : 0;
		}
		Ui::AddSkip(inner);
		const auto slider = inner->add(
			object_ptr<Ui::SettingsSlider>(inner, st::settingsSlider),
			st::settingsBigScalePadding);
		for (const auto kind : kinds) {
			slider->addSection(Text(KindPhrase(kind)));
		}
		slider->setActiveSectionFast(**tab);
		const auto list = inner->add(object_ptr<Ui::VerticalLayout>(inner));
		const auto fillList = [=](int index) {
			list->clear();
			const auto kind = kinds[index];
			auto any = false;
			Ui::AddSkip(list);
			for (const auto &chat : usage) {
				if (chat.kind != kind) {
					continue;
				}
				any = true;
				const auto peer = session->data().peer(chat.peer);
				Settings::AddButtonWithLabel(
					list,
					rpl::single(peer->name()),
					rpl::single(Ui::FormatSizeText(chat.total())),
					st::settingsButtonNoIcon
				)->setClickedCallback([=] {
					controller->show(Box(ChatUsageBox, controller, chat, refresh));
				});
			}
			if (!any) {
				Ui::AddDividerText(list, Value(Phrase::UsageEmpty));
			}
			Ui::AddSkip(list);
		};
		fillList(**tab);
		slider->sectionActivated(
		) | rpl::on_next([=](int index) {
			*tab = index;
			fillList(index);
		}, slider->lifetime());
	};
	(*refill)();
}

// Settings > TGHub > Message saving > Storage usage.
class StorageUsageSection final
	: public Settings::Section<StorageUsageSection> {
public:
	StorageUsageSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

};

StorageUsageSection::StorageUsageSection(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Settings::Section<StorageUsageSection>(parent, controller) {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	SetupStorageUsage(content, controller);
	Ui::ResizeFitChild(this, content);
}

rpl::producer<QString> StorageUsageSection::title() {
	return Value(Phrase::StorageUsage);
}

// Settings > TGHub > Message saving.
class MessageSavingSection final
	: public Settings::Section<MessageSavingSection> {
public:
	MessageSavingSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

};

MessageSavingSection::MessageSavingSection(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Settings::Section<MessageSavingSection>(parent, controller) {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	SetupMessageSaving(content, controller, [=] {
		showOther(StorageUsageSection::Id());
	});
	Ui::ResizeFitChild(this, content);
}

rpl::producer<QString> MessageSavingSection::title() {
	return Value(Phrase::MessageSaving);
}

// Settings > TGHub > Ghost Mode.
class GhostModeSection final : public Settings::Section<GhostModeSection> {
public:
	GhostModeSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

};

GhostModeSection::GhostModeSection(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Settings::Section<GhostModeSection>(parent, controller) {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	const auto session = &controller->session();
	const auto settings = content->lifetime().make_state<
		rpl::variable<Ghost::Settings>
	>(Ghost::Value(session));
	SetupGhostMode(content, controller->uiShow(), session, settings);
	Ui::ResizeFitChild(this, content);
}

rpl::producer<QString> GhostModeSection::title() {
	return Value(Phrase::GhostMode);
}

// Settings > TGHub > Appearance.
class AppearanceSection final : public Settings::Section<AppearanceSection> {
public:
	AppearanceSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

};

AppearanceSection::AppearanceSection(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Settings::Section<AppearanceSection>(parent, controller) {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	Interface::SetupAppearance(content, controller);
	SetupAppIcon(content);
	Ui::ResizeFitChild(this, content);
}

rpl::producer<QString> AppearanceSection::title() {
	return Value(Phrase::Appearance);
}

// Settings > TGHub > Behavior.
class BehaviorSection final : public Settings::Section<BehaviorSection> {
public:
	BehaviorSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

};

BehaviorSection::BehaviorSection(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Settings::Section<BehaviorSection>(parent, controller) {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	Interface::SetupBehavior(content, controller);
	Ui::ResizeFitChild(this, content);
}

rpl::producer<QString> BehaviorSection::title() {
	return Value(Phrase::Behavior);
}

// Settings > TGHub: every TGHub setting, as in AyuGram.
class TGHubSection final : public Settings::Section<TGHubSection> {
public:
	TGHubSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

};

TGHubSection::TGHubSection(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Settings::Section<TGHubSection>(parent, controller) {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	const auto session = &controller->session();

	Ui::AddSkip(content);
	auto count = Ghost::Value(
		session
	) | rpl::map([](const Ghost::Settings &settings) {
		return QString::number(CountEnabled(settings.options))
			+ '/'
			+ QString::number(Ghost::kAllOptions.size());
	});
	Settings::AddButtonWithLabel(
		content,
		Value(Phrase::GhostMode),
		std::move(count),
		st::settingsButton,
		{ &st::menuIconStealth }
	)->setClickedCallback([=] {
		showOther(GhostModeSection::Id());
	});
	Settings::AddButtonWithLabel(
		content,
		Value(Phrase::MessageSaving),
		rpl::single(QString()),
		st::settingsButton,
		{ &st::menuIconDelete }
	)->setClickedCallback([=] {
		showOther(MessageSavingSection::Id());
	});
	Settings::AddButtonWithLabel(
		content,
		Value(SyncPhrase::Title),
		Sync::ShortStatus(session),
		st::settingsButton,
		{ &st::menuIconDevices }
	)->setClickedCallback([=] {
		showOther(Sync::SettingsId());
	});
	Ui::AddSkip(content);
	Ui::AddDividerText(content, Value(Phrase::AccountSettingsAbout));

	Ui::AddSkip(content);
	Settings::AddButtonWithIcon(
		content,
		Value(Phrase::Appearance),
		st::settingsButton,
		{ &st::menuIconPalette }
	)->setClickedCallback([=] {
		showOther(AppearanceSection::Id());
	});
	Settings::AddButtonWithIcon(
		content,
		Value(Phrase::Behavior),
		st::settingsButton,
		{ &st::menuIconManage }
	)->setClickedCallback([=] {
		showOther(BehaviorSection::Id());
	});
	Ui::AddSkip(content);
	Ui::AddDividerText(content, Value(Phrase::AppSettingsAbout));
	Ui::AddSkip(content);
	Ui::AddDividerText(content, rpl::single(SyncCoreStatus()));

	Ui::ResizeFitChild(this, content);
}

rpl::producer<QString> TGHubSection::title() {
	return rpl::single(u"TGHub"_q);
}

} // namespace

Settings::Type SettingsId() {
	return TGHubSection::Id();
}

Settings::Type MessageSavingId() {
	return MessageSavingSection::Id();
}

void AddSettingsButton(Settings::Builder::SectionBuilder &builder) {
	const auto showOther = builder.showOther();
	builder.addButton({
		.id = u"main/tghub"_q,
		.title = rpl::single(u"TGHub"_q),
		.icon = { &st::menuIconCustomize },
		.onClick = [=] { showOther(SettingsId()); },
		.keywords = {
			u"tghub"_q,
			u"ghost"_q,
			QString::fromUtf8("призрак"),
			u"icon"_q,
			QString::fromUtf8("иконка"),
		},
	});
}

} // namespace TGHub
