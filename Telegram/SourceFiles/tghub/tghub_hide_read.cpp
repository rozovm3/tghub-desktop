/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_hide_read.h"

#include "base/timer.h"
#include "base/weak_ptr.h"
#include "data/data_forum_topic.h"
#include "data/data_peer.h"
#include "data/data_replies_list.h"
#include "data/data_saved_messages.h"
#include "data/data_saved_sublist.h"
#include "data/data_thread.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_unread_things.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "tghub/tghub_exceptions.h"
#include "tghub/tghub_ghost.h"

#include <QtCore/QDataStream>

namespace TGHub::HideRead {
namespace {

// A QByteArray in the account's encrypted prefs: version, count, then
// peer, root, till, hidden, server for each mark, then the date of each one:
// earlier builds don't read so far.
constexpr auto kMarksKey = std::string_view("tghub_hide_read");
constexpr auto kElsewhereKey = std::string_view("tghub_sync_seen");
constexpr auto kVersion = qint32(1);
constexpr auto kMaxMarks = 4096;
constexpr auto kSaveDelay = crl::time(1000);
constexpr auto kElsewhereDelay = crl::time(100);

using Key = std::pair<PeerId, MsgId>;

struct Mark {
	MsgId till = 0;
	int hidden = 0;
	// The server's unread count when hidden was last right.
	int server = 0;
	// Of the message, zero if it isn't known.
	TimeId date = 0;
	// Shown() takes it into account. Switched mark by mark, each one inside
	// its chat's unread state notifier, so the chat list totals follow.
	bool applied = false;
};

class State final {
public:
	explicit State(not_null<Main::Session*> session);

	// Only a mark that is applied.
	[[nodiscard]] const Mark *find(const Key &key) const;
	[[nodiscard]] const Mark *lookup(const Key &key) const;

	void set(const Key &key, Mark mark);
	void countChanging(const Key &key, int count);

	[[nodiscard]] rpl::producer<> shownValue(const Key &key) const;

	void seen(const Key &key, not_null<HistoryItem*> item);
	[[nodiscard]] rpl::producer<SeenTill> seenNew() const;
	void seenElsewhere(const Key &key, MsgId till);
	void opened(not_null<History*> history);
	[[nodiscard]] std::vector<SeenTill> all() const;

private:
	// Reads of the chat are held back, so its marks count.
	[[nodiscard]] bool active(const Key &key) const;
	void load();
	void loadElsewhere();
	void save();
	void saveElsewhere();
	void apply();
	// False: not known yet.
	[[nodiscard]] bool applyElsewhere(const Key &key, MsgId till);
	void applyWaiting(PeerId peer = 0);
	void changeShown(const Key &key, Fn<void()> change);

	const not_null<Main::Session*> _session;
	base::flat_map<Key, Mark> _marks;
	base::flat_map<Key, MsgId> _elsewhere; // Not applied yet.
	rpl::event_stream<SeenTill> _seenNew;
	base::Timer _saveTimer;
	base::Timer _elsewhereTimer;
	rpl::event_stream<Key> _shownChanges;
	rpl::lifetime _lifetime;

};

[[nodiscard]] auto &States() {
	static auto result = base::flat_map<
		not_null<Main::Session*>,
		std::unique_ptr<State>>();
	return result;
}

[[nodiscard]] State *Lookup(not_null<Main::Session*> session) {
	auto &states = States();
	const auto i = states.find(session);
	return (i != end(states)) ? i->second.get() : nullptr;
}

[[nodiscard]] Key KeyFor(not_null<const History*> history, MsgId rootId) {
	return { history->peer->id, rootId };
}

[[nodiscard]] not_null<History*> HistoryOf(
		not_null<const Data::SavedSublist*> sublist) {
	return sublist->parent()->owningHistory();
}

// Topic root ids are positive, the direct messages of a user go below zero.
[[nodiscard]] MsgId RootOf(not_null<const Data::SavedSublist*> sublist) {
	return MsgId(-int64(sublist->sublistPeer()->id.value));
}

State::State(not_null<Main::Session*> session)
: _session(session)
, _saveTimer([=] { save(); })
, _elsewhereTimer([=] { applyWaiting(); }) {
	load();
	loadElsewhere();
	rpl::merge(
		Ghost::Changed(),
		Exceptions::Changes(
		) | rpl::filter([=](not_null<Main::Session*> changed) {
			return (changed == _session);
		}) | rpl::to_empty
	) | rpl::on_next([=] {
		apply();
	}, _lifetime);
}

bool State::active(const Key &key) const {
	return Ghost::HidesReadLocally(_session, key.first);
}

const Mark *State::find(const Key &key) const {
	const auto result = lookup(key);
	return (result && result->applied) ? result : nullptr;
}

const Mark *State::lookup(const Key &key) const {
	const auto i = _marks.find(key);
	return (i != end(_marks)) ? &i->second : nullptr;
}

void State::set(const Key &key, Mark mark) {
	mark.applied = active(key);
	changeShown(key, [&] {
		if (mark.hidden > 0) {
			_marks[key] = mark;
		} else {
			_marks.remove(key);
		}
	});
	_saveTimer.callOnce(kSaveDelay);
}

void State::countChanging(const Key &key, int count) {
	if (_elsewhere.contains(key)) {
		_elsewhereTimer.callOnce(kElsewhereDelay);
	}
	const auto i = _marks.find(key);
	if (i == end(_marks)) {
		return;
	}
	auto &mark = i->second;
	if (count < mark.server) {
		// Read from the oldest unread message on: those hidden go first.
		mark.hidden = std::max(mark.hidden - (mark.server - count), 0);
	}
	mark.server = count;
	if (mark.hidden <= 0) {
		_marks.erase(i);
	}
	_saveTimer.callOnce(kSaveDelay);
}

rpl::producer<> State::shownValue(const Key &key) const {
	return rpl::single(rpl::empty) | rpl::then(
		_shownChanges.events(
		) | rpl::filter([=](const Key &changed) {
			return (changed == key);
		}) | rpl::to_empty);
}

void State::seen(const Key &key, not_null<HistoryItem*> item) {
	_seenNew.fire({ key.first, key.second, item->id, item->date() });
}

rpl::producer<SeenTill> State::seenNew() const {
	return _seenNew.events();
}

void State::seenElsewhere(const Key &key, MsgId till) {
	const auto was = _elsewhere.size();
	if (!till) {
		_elsewhere.remove(key);
		if (lookup(key)) {
			set(key, Mark());
		}
	} else if (applyElsewhere(key, till)) {
		_elsewhere.remove(key);
	} else {
		const auto waits = _elsewhere.contains(key);
		if (!waits && _elsewhere.size() >= kMaxMarks) {
			return;
		}
		_elsewhere[key] = till;
		saveElsewhere();
		return;
	}
	if (_elsewhere.size() != was) {
		saveElsewhere();
	}
}

void State::opened(not_null<History*> history) {
	applyWaiting(history->peer->id);
}

std::vector<SeenTill> State::all() const {
	auto result = std::vector<SeenTill>();
	for (const auto &[key, mark] : _marks) {
		const auto &[peerId, rootId] = key;
		if (rootId) {
			// Not the comments of a post, nor messages of a channel.
			const auto peer = _session->data().peerLoaded(peerId);
			if (rootId < 0 || !peer || !peer->isForum()) {
				continue;
			}
		}
		const auto item = mark.date
			? nullptr
			: _session->data().message(peerId, mark.till);
		if (const auto date = item ? item->date() : mark.date) {
			result.push_back({ peerId, rootId, mark.till, date });
		}
	}
	return result;
}

void State::applyWaiting(PeerId peer) {
	auto known = std::vector<Key>();
	for (const auto &[key, till] : _elsewhere) {
		if ((!peer || key.first == peer) && applyElsewhere(key, till)) {
			known.push_back(key);
		}
	}
	for (const auto &key : known) {
		_elsewhere.remove(key);
	}
	if (!known.empty()) {
		saveElsewhere();
	}
}

bool State::applyElsewhere(const Key &key, MsgId till) {
	const auto history = _session->data().historyLoaded(key.first);
	if (!history || !active(key)) {
		return false;
	}
	auto unread = 0;
	auto still = std::optional<int>();
	auto last = (HistoryItem*)nullptr;
	if (key.second) {
		const auto topic = history->peer->forumTopicFor(key.second);
		const auto replies = topic ? topic->replies().get() : nullptr;
		if (!replies || !replies->unreadCountKnown()) {
			return false;
		} else if (till <= replies->computeInboxReadTillFull()) {
			return true;
		}
		unread = replies->unreadCountCurrent();
		still = replies->tghubStillUnread(till);
		last = topic->lastServerMessage();
	} else {
		if (history->isForum()
			|| history->amMonoforumAdmin()
			|| !history->trackUnreadMessages()) {
			return true;
		} else if (!history->unreadCountKnown()) {
			return false;
		} else if (till <= history->inboxReadTillId()) {
			return true;
		}
		unread = history->unreadCount();
		still = history->countStillUnreadLocal(till);
		last = history->lastServerMessage();
	}
	if (last && last->id <= till) {
		still = 0; // Known without the messages of the chat.
	} else if (!still) {
		return false;
	}
	set(key, {
		.till = till,
		.hidden = std::max(unread - *still, 0),
		.server = unread,
	});
	return true;
}

void State::loadElsewhere() {
	const auto data = _session->local().readPref<QByteArray>(
		kElsewhereKey,
		QByteArray());
	if (data.isEmpty()) {
		return;
	}
	auto stream = QDataStream(data);
	auto version = qint32();
	auto count = qint32();
	stream >> version >> count;
	if (version != kVersion || count < 0 || count > kMaxMarks) {
		return;
	}
	for (auto i = 0; i != count; ++i) {
		auto peer = quint64();
		auto root = qint64();
		auto till = qint64();
		stream >> peer >> root >> till;
		if (stream.status() != QDataStream::Ok) {
			return;
		}
		_elsewhere[{ DeserializePeerId(peer), MsgId(root) }] = MsgId(till);
	}
}

void State::saveElsewhere() {
	if (_elsewhere.empty()) {
		_session->local().clearPref(kElsewhereKey);
		return;
	}
	auto data = QByteArray();
	{
		auto stream = QDataStream(&data, QIODevice::WriteOnly);
		stream << kVersion << qint32(_elsewhere.size());
		for (const auto &[key, till] : _elsewhere) {
			stream
				<< SerializePeerId(key.first)
				<< qint64(key.second.bare)
				<< qint64(till.bare);
		}
	}
	_session->local().writePref<QByteArray>(kElsewhereKey, data);
}

void State::apply() {
	for (auto &[key, mark] : _marks) {
		const auto active = this->active(key);
		if (mark.applied != active) {
			const auto raw = &mark;
			changeShown(key, [=] { raw->applied = active; });
		}
	}
}

void State::changeShown(const Key &key, Fn<void()> change) {
	if (key.second) {
		change();
		_shownChanges.fire_copy(key);
	} else if (const auto history = _session->data().historyLoaded(
			key.first)) {
		history->tghubChangeShownUnread(std::move(change));
	} else {
		change();
	}
}

void State::load() {
	const auto data = _session->local().readPref<QByteArray>(
		kMarksKey,
		QByteArray());
	if (data.isEmpty()) {
		return;
	}
	auto stream = QDataStream(data);
	auto version = qint32();
	auto count = qint32();
	stream >> version >> count;
	if (version != kVersion
		|| count < 0
		|| count > kMaxMarks
		|| stream.status() != QDataStream::Ok) {
		return;
	}
	auto keys = std::vector<Key>();
	for (auto i = 0; i != count; ++i) {
		auto peer = quint64();
		auto root = qint64();
		auto till = qint64();
		auto hidden = qint32();
		auto server = qint32();
		stream >> peer >> root >> till >> hidden >> server;
		if (stream.status() != QDataStream::Ok) {
			_marks.clear();
			return;
		}
		const auto key = Key{ DeserializePeerId(peer), MsgId(root) };
		keys.push_back(key);
		if (hidden > 0) {
			_marks.emplace(key, Mark{
				.till = MsgId(till),
				.hidden = hidden,
				.server = server,
				.applied = active(key),
			});
		}
	}
	for (const auto &key : keys) {
		auto date = qint32();
		stream >> date;
		if (stream.status() != QDataStream::Ok) {
			return; // Of an earlier build.
		}
		const auto i = _marks.find(key);
		if (i != end(_marks)) {
			i->second.date = date;
		}
	}
}

void State::save() {
	if (_marks.empty()) {
		_session->local().clearPref(kMarksKey);
		return;
	}
	// Past the limit the oldest chats of the map go: they only make some
	// old unread messages show again.
	const auto skip = std::max(int(_marks.size()) - kMaxMarks, 0);
	auto data = QByteArray();
	{
		auto stream = QDataStream(&data, QIODevice::WriteOnly);
		stream << kVersion << qint32(_marks.size() - skip);
		auto index = 0;
		for (const auto &[key, mark] : _marks) {
			if (index++ < skip) {
				continue;
			}
			stream
				<< SerializePeerId(key.first)
				<< qint64(key.second.bare)
				<< qint64(mark.till.bare)
				<< qint32(mark.hidden)
				<< qint32(mark.server);
		}
		index = 0;
		for (const auto &[key, mark] : _marks) {
			if (index++ >= skip) {
				stream << qint32(mark.date);
			}
		}
	}
	_session->local().writePref<QByteArray>(kMarksKey, data);
}

void SeenNow(not_null<HistoryItem*> item) {
	const auto history = item->history();
	const auto session = &history->session();
	const auto state = Lookup(session);
	if (!state
		|| !Ghost::HidesReadLocally(session, history->peer->id)
		|| !item->isRegular()
		|| history->isForum()
		|| history->amMonoforumAdmin()
		|| !history->trackUnreadMessages()
		|| !history->unreadCountKnown()
		|| item->id <= history->inboxReadTillId()) {
		return;
	}
	const auto key = KeyFor(history, MsgId());
	if (const auto mark = state->lookup(key); mark && mark->till >= item->id) {
		return;
	}
	const auto still = history->countStillUnreadLocal(item->id);
	if (!still) {
		return;
	}
	const auto unread = history->unreadCount();
	state->set(key, {
		.till = item->id,
		.hidden = std::max(unread - *still, 0),
		.server = unread,
		.date = item->date(),
	});
	state->seen(key, item);
}

} // namespace

rpl::producer<SeenTill> SeenNew(not_null<Main::Session*> session) {
	const auto state = Lookup(session);
	return state ? state->seenNew() : rpl::never<SeenTill>();
}

void SeenElsewhere(
		not_null<Main::Session*> session,
		PeerId peer,
		MsgId rootId,
		MsgId till) {
	if (const auto state = Lookup(session)) {
		state->seenElsewhere({ peer, rootId }, till);
	}
}

void Opened(not_null<History*> history) {
	if (const auto state = Lookup(&history->session())) {
		state->opened(history);
	}
}

MsgId SeenHere(
		not_null<Main::Session*> session,
		PeerId peer,
		MsgId rootId) {
	const auto state = Lookup(session);
	const auto mark = state ? state->lookup({ peer, rootId }) : nullptr;
	return mark ? mark->till : MsgId();
}

std::vector<SeenTill> SeenAll(not_null<Main::Session*> session) {
	const auto state = Lookup(session);
	return state ? state->all() : std::vector<SeenTill>();
}

void Start(not_null<Main::Session*> session) {
	States().emplace(session, std::make_unique<State>(session));
	session->lifetime().add([=] {
		States().remove(session);
	});
}

void Seen(not_null<HistoryItem*> item) {
	const auto session = &item->history()->session();
	const auto peer = item->history()->peer->id;
	if (!Ghost::HidesReadLocally(session, peer) || !item->isRegular()) {
		return;
	}
	const auto id = item->fullId();
	crl::on_main(session, [=] {
		if (const auto item = session->data().message(id)) {
			SeenNow(item);
		}
	});
}

void Seen(
		not_null<Data::RepliesList*> replies,
		not_null<History*> history,
		MsgId rootId,
		not_null<HistoryItem*> item) {
	const auto session = &history->session();
	const auto state = Lookup(session);
	if (!state
		|| !Ghost::HidesReadLocally(session, history->peer->id)
		|| !item->isRegular()
		|| !replies->unreadCountKnown()
		|| item->id <= replies->computeInboxReadTillFull()) {
		return;
	}
	const auto key = KeyFor(history, rootId);
	if (const auto mark = state->lookup(key); mark && mark->till >= item->id) {
		return;
	}
	const auto still = replies->tghubStillUnread(item->id);
	if (!still) {
		return;
	}
	const auto unread = replies->unreadCountCurrent();
	state->set(key, {
		.till = item->id,
		.hidden = std::max(unread - *still, 0),
		.server = unread,
		.date = item->date(),
	});
	if (history->isForum()) {
		state->seen(key, item);
	}
}

int Shown(not_null<const History*> history, int unread) {
	return Shown(history, MsgId(), unread);
}

int Shown(not_null<const History*> history, MsgId rootId, int unread) {
	const auto state = Lookup(&history->session());
	const auto mark = state ? state->find(KeyFor(history, rootId)) : nullptr;
	return mark ? std::max(unread - mark->hidden, 0) : unread;
}

MsgId ReadTill(not_null<const History*> history, MsgId serverReadTill) {
	return ReadTill(history, MsgId(), serverReadTill);
}

MsgId ReadTill(
		not_null<const History*> history,
		MsgId rootId,
		MsgId serverReadTill) {
	const auto state = Lookup(&history->session());
	const auto mark = state ? state->find(KeyFor(history, rootId)) : nullptr;
	return mark ? std::max(mark->till, serverReadTill) : serverReadTill;
}

void UnreadCountChanging(
		not_null<const History*> history,
		MsgId rootId,
		int count) {
	if (const auto state = Lookup(&history->session())) {
		state->countChanging(KeyFor(history, rootId), count);
	}
}

rpl::producer<> ShownValue(not_null<const History*> history, MsgId rootId) {
	if (const auto state = Lookup(&history->session())) {
		return state->shownValue(KeyFor(history, rootId));
	}
	return rpl::single(rpl::empty);
}

void Seen(
		not_null<Data::SavedSublist*> sublist,
		not_null<HistoryItem*> item) {
	const auto history = HistoryOf(sublist);
	const auto session = &history->session();
	const auto state = Lookup(session);
	if (!state
		|| !sublist->inMonoforum()
		|| !Ghost::HidesReadLocally(session, history->peer->id)
		|| !item->isRegular()
		|| !sublist->unreadCountKnown()
		|| item->id <= sublist->computeInboxReadTillFull()) {
		return;
	}
	const auto key = KeyFor(history, RootOf(sublist));
	if (const auto mark = state->lookup(key); mark && mark->till >= item->id) {
		return;
	}
	const auto still = sublist->tghubStillUnread(item->id);
	if (!still) {
		return;
	}
	const auto unread = sublist->unreadCountCurrent();
	state->set(key, {
		.till = item->id,
		.hidden = std::max(unread - *still, 0),
		.server = unread,
	});
}

int Shown(not_null<const Data::SavedSublist*> sublist, int unread) {
	return Shown(HistoryOf(sublist), RootOf(sublist), unread);
}

MsgId ReadTill(
		not_null<const Data::SavedSublist*> sublist,
		MsgId serverReadTill) {
	return ReadTill(HistoryOf(sublist), RootOf(sublist), serverReadTill);
}

void UnreadCountChanging(
		not_null<const Data::SavedSublist*> sublist,
		int count) {
	UnreadCountChanging(HistoryOf(sublist), RootOf(sublist), count);
}

rpl::producer<> ShownValue(not_null<const Data::SavedSublist*> sublist) {
	return ShownValue(HistoryOf(sublist), RootOf(sublist));
}

bool HidesUnreadThings(
		not_null<const History*> history,
		MsgId rootId,
		const HistoryUnreadThings::ConstProxy &things) {
	const auto state = Lookup(&history->session());
	const auto mark = state ? state->find(KeyFor(history, rootId)) : nullptr;
	const auto count = things.count(0);
	return mark
		&& (count > 0)
		&& (things.loadedCount() >= count)
		&& (things.maxLoaded() <= mark->till);
}

bool ShowsMentions(not_null<const Data::Thread*> thread) {
	const auto things = thread->unreadMentions();
	return things.has() && !HidesUnreadThings(thread, things);
}

bool ShowsReactions(not_null<const Data::Thread*> thread) {
	const auto things = thread->unreadReactions();
	return things.has() && !HidesUnreadThings(thread, things);
}

bool HidesUnreadThings(
		not_null<const Data::Thread*> thread,
		const HistoryUnreadThings::ConstProxy &things) {
	if (const auto sublist = thread->asSublist()) {
		return HidesUnreadThings(HistoryOf(sublist), RootOf(sublist), things);
	}
	return HidesUnreadThings(
		thread->owningHistory(),
		thread->topicRootId(),
		things);
}

} // namespace TGHub::HideRead
