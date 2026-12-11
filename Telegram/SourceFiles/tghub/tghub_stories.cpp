/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_stories.h"

#include "data/data_session.h"
#include "main/main_session.h"
#include "tghub/tghub_ghost.h"
#include "tghub/tghub_lang.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/widgets/labels.h"
#include "styles/style_layers.h"

namespace TGHub::Ghost {

bool StoryViewPrompt::holds(
		not_null<Main::Session*> session,
		FullStoryId id,
		bool viewed,
		std::shared_ptr<Ui::Show> show) {
	const auto settings = Get(session);
	if (!settings.suggestForStories
		|| (settings.options & Option::DontReadStories)
		|| (id.peer == session->userPeerId())) {
		return false;
	}
	switch (_state) {
	case State::Answered:
		return false;
	case State::Asking:
		_held.push_back({ id, viewed });
		return true;
	case State::NotAsked:
		break;
	}
	_state = State::Asking;
	_session = base::make_weak(session);
	_held.push_back({ id, viewed });

	const auto weak = base::make_weak(this);
	show->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(Value(Phrase::GhostMode));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			Value(Phrase::StoryPromptText),
			st::boxLabel));
		box->setCloseByOutsideClick(false);
		const auto choose = [=](bool hide) {
			if (const auto strong = weak.get()) {
				strong->answer(hide);
			}
			box->closeBox();
		};
		box->addButton(Value(Phrase::StoryPromptHide), [=] {
			choose(true);
		});
		box->addButton(Value(Phrase::StoryPromptView), [=] {
			choose(false);
		});
		box->boxClosing() | rpl::on_next([=] {
			if (const auto strong = weak.get()) {
				strong->dismissed();
			}
		}, box->lifetime());
	}));
	return true;
}

void StoryViewPrompt::answer(bool hide) {
	if (_state != State::Asking) {
		return;
	}
	_state = State::Answered;
	const auto held = base::take(_held);
	const auto session = _session.get();
	if (!session) {
		return;
	}
	if (hide) {
		// In effect at once: the held views are marked seen here only.
		auto settings = Get(session);
		settings.options |= Option::DontReadStories;
		Set(session, settings);
	}
	auto &stories = session->data().stories();
	for (const auto &view : held) {
		stories.markAsRead(view.id, view.viewed);
	}
}

void StoryViewPrompt::dismissed() {
	if (_state != State::Asking) {
		return;
	}
	// Closed without an answer: nothing is sent, the next view asks again.
	_state = State::NotAsked;
	_held.clear();
}

} // namespace TGHub::Ghost
