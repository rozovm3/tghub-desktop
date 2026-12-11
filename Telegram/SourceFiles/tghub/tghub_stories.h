/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/weak_ptr.h"
#include "data/data_stories.h"

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class Show;
} // namespace Ui

namespace TGHub::Ghost {

// "Suggest Ghost Mode for stories": while "Don't read stories" is off, the
// first story view of an opened story viewer waits while the user is asked
// whether to send views; the story stands still meanwhile (the question is
// a layer over it). "Don't send" turns "Don't read stories" on before the
// held views go out, so they are marked seen on this device only; "View
// normally" lets them through. Closing the question sends nothing and asks
// again at the next view. Own stories are never asked about. One answer
// per opened viewer: Media::Stories::Controller owns one of these.
class StoryViewPrompt final : public base::has_weak_ptr {
public:
	// Stories::Controller::markAsRead: whether this view waits.
	[[nodiscard]] bool holds(
		not_null<Main::Session*> session,
		FullStoryId id,
		bool viewed,
		std::shared_ptr<Ui::Show> show);

private:
	enum class State {
		NotAsked,
		Asking,
		Answered,
	};
	struct Held {
		FullStoryId id;
		bool viewed = false;
	};

	void answer(bool hide);
	void dismissed();

	State _state = State::NotAsked;
	base::weak_ptr<Main::Session> _session;
	std::vector<Held> _held;

};

} // namespace TGHub::Ghost
