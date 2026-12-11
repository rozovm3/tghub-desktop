/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_settings.h"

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
	}
	Unexpected("Option in TGHub::OptionPhrase.");
}

[[nodiscard]] Options AllOptions() {
	auto result = Options();
	for (const auto option : Ghost::kAllOptions) {
		result |= option;
	}
	return result;
}

[[nodiscard]] int CountEnabled(Options options) {
	return int(ranges::count_if(Ghost::kAllOptions, [&](Option option) {
		return (options & option) != 0;
	}));
}

// "Ghost Mode N/4": the switch turns all options on or off, a click on the
// row opens the options, as in AyuGram for Android.
void SetupGhostMode(
		not_null<Ui::VerticalLayout*> container,
		not_null<Main::Session*> session) {
	Ui::AddSkip(container);

	const auto options = container->lifetime().make_state<
		rpl::variable<Options>
	>(Ghost::Value(session));

	auto title = rpl::combine(
		Value(Phrase::GhostMode),
		options->value()
	) | rpl::map([](const QString &text, Options value) {
		return text
			+ ' '
			+ QString::number(CountEnabled(value))
			+ '/'
			+ QString::number(Ghost::kAllOptions.size());
	});
	auto details = rpl::combine(
		Value(Phrase::GhostMode),
		options->value()
	) | rpl::map([](const QString &, Options value) {
		auto names = QStringList();
		for (const auto option : Ghost::kAllOptions) {
			if (value & option) {
				names.push_back(Text(OptionPhrase(option)));
			}
		}
		return names.join(u", "_q);
	});
	const auto [button, toggle, checkView] = Settings::SetupSplitToggle(
		container,
		std::move(title),
		&st::menuIconStealth,
		(options->current() != 0),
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
		Ghost::Set(session, options->current() ? Options() : AllOptions());
	});
	options->value(
	) | rpl::on_next([=](Options value) {
		checkView->setChecked(value != 0, anim::type::normal);
	}, toggle->lifetime());

	const auto inner = wrap->entity();
	for (const auto option : Ghost::kAllOptions) {
		const auto checkbox = inner->add(
			object_ptr<Ui::Checkbox>(
				inner,
				Value(OptionPhrase(option)),
				(options->current() & option) != 0,
				st::settingsCheckbox),
			st::settingsCheckboxPadding);
		checkbox->checkedChanges(
		) | rpl::on_next([=](bool checked) {
			auto now = Ghost::Get(session);
			if (checked) {
				now |= option;
			} else {
				now &= ~Options(option);
			}
			Ghost::Set(session, now);
		}, checkbox->lifetime());
		options->changes(
		) | rpl::on_next([=](Options value) {
			checkbox->setChecked((value & option) != 0);
		}, checkbox->lifetime());
	}

	Ui::AddSkip(container);
	Ui::AddDividerText(container, Value(Phrase::GhostModeAbout));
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
	SetupGhostMode(content, &controller->session());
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
