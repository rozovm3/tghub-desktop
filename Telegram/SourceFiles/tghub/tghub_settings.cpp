/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_settings.h"

#include "base/event_filter.h"
#include "main/main_session.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "settings/settings_notifications_common.h"
#include "tghub/tghub_ghost.h"
#include "tghub/tghub_lang.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/vertical_list.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

namespace TGHub {
namespace {

using Ghost::Option;
using Ghost::Options;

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
void AddToggle(
		not_null<Ui::VerticalLayout*> container,
		not_null<Main::Session*> session,
		not_null<rpl::variable<Ghost::Settings>*> settings,
		Phrase title,
		Phrase about,
		bool Ghost::Settings::*field) {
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
		Ghost::Toggle(session);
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
		) | rpl::on_next([=](bool checked) {
			Update(session, [&](Ghost::Settings &value) {
				if (checked) {
					value.options |= option;
				} else {
					value.options &= ~Options(option);
				}
			});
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
		&Ghost::Settings::readAfterAction);
	AddToggle(
		container,
		session,
		settings,
		Phrase::UseScheduledMessages,
		Phrase::UseScheduledMessagesAbout,
		&Ghost::Settings::useScheduledMessages);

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
	const auto settings = content->lifetime().make_state<
		rpl::variable<Ghost::Settings>
	>(Ghost::Value(session));
	SetupGhostMode(content, session, settings);
	Ui::ResizeFitChild(this, content);
}

rpl::producer<QString> TGHubSection::title() {
	return rpl::single(u"TGHub"_q);
}

} // namespace

Settings::Type SettingsId() {
	return TGHubSection::Id();
}

void AddSettingsButton(Settings::Builder::SectionBuilder &builder) {
	const auto showOther = builder.showOther();
	builder.addButton({
		.id = u"main/tghub"_q,
		.title = rpl::single(u"TGHub"_q),
		.icon = { &st::menuIconStealth },
		.onClick = [=] { showOther(SettingsId()); },
		.keywords = {
			u"tghub"_q,
			u"ghost"_q,
			QString::fromUtf8("призрак"),
		},
	});
}

} // namespace TGHub
