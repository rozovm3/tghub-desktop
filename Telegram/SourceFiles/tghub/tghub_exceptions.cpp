/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_exceptions.h"

#include "data/data_chat_participant_status.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "tghub/tghub_lang.h"
#include "ui/widgets/popup_menu.h"
#include "styles/style_media_player.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QDataStream>

namespace TGHub::Exceptions {
namespace {

// A QByteArray in the account's encrypted prefs: version, count, then
// peer, saving, reading, typing for each chat.
constexpr auto kExceptionsKey = std::string_view("tghub_exceptions");
constexpr auto kVersion = qint32(1);
constexpr auto kMaxChats = 100000;

struct Chat {
	Choice saving = Choice::Default;
	Choice reading = Choice::Default;
	Choice typing = Choice::Default;

	[[nodiscard]] Choice get(Kind kind) const {
		switch (kind) {
		case Kind::Saving: return saving;
		case Kind::Reading: return reading;
		case Kind::Typing: return typing;
		}
		Unexpected("Kind in Exceptions::Chat::get.");
	}
	void set(Kind kind, Choice choice) {
		switch (kind) {
		case Kind::Saving: saving = choice; return;
		case Kind::Reading: reading = choice; return;
		case Kind::Typing: typing = choice; return;
		}
		Unexpected("Kind in Exceptions::Chat::set.");
	}
	[[nodiscard]] bool empty() const {
		return (saving == Choice::Default)
			&& (reading == Choice::Default)
			&& (typing == Choice::Default);
	}
};

using Chats = base::flat_map<PeerId, Chat>;

[[nodiscard]] rpl::event_stream<not_null<Main::Session*>> &ChangesStream() {
	static auto result = rpl::event_stream<not_null<Main::Session*>>();
	return result;
}

[[nodiscard]] Choice ReadChoice(quint8 value) {
	return (value <= quint8(Choice::Always))
		? Choice(value)
		: Choice::Default;
}

[[nodiscard]] Chats Load(not_null<Main::Session*> session) {
	auto result = Chats();
	const auto data = session->local().readPref<QByteArray>(
		kExceptionsKey,
		QByteArray());
	if (data.isEmpty()) {
		return result;
	}
	auto stream = QDataStream(data);
	auto version = qint32();
	auto count = qint32();
	stream >> version >> count;
	if (version != kVersion
		|| count < 0
		|| count > kMaxChats
		|| stream.status() != QDataStream::Ok) {
		return result;
	}
	for (auto i = 0; i != count; ++i) {
		auto peer = quint64();
		auto saving = quint8();
		auto reading = quint8();
		auto typing = quint8();
		stream >> peer >> saving >> reading >> typing;
		if (stream.status() != QDataStream::Ok) {
			return Chats();
		}
		const auto chat = Chat{
			.saving = ReadChoice(saving),
			.reading = ReadChoice(reading),
			.typing = ReadChoice(typing),
		};
		if (!chat.empty()) {
			result.emplace(DeserializePeerId(peer), chat);
		}
	}
	return result;
}

void Save(not_null<Main::Session*> session, const Chats &chats) {
	if (chats.empty()) {
		session->local().clearPref(kExceptionsKey);
		return;
	}
	auto data = QByteArray();
	{
		auto stream = QDataStream(&data, QIODevice::WriteOnly);
		stream << kVersion << qint32(chats.size());
		for (const auto &[peer, chat] : chats) {
			stream
				<< SerializePeerId(peer)
				<< quint8(chat.saving)
				<< quint8(chat.reading)
				<< quint8(chat.typing);
		}
	}
	session->local().writePref<QByteArray>(kExceptionsKey, data);
}

// Read once for each account, the checks are asked often.
[[nodiscard]] Chats &Loaded(not_null<Main::Session*> session) {
	static auto loaded = base::flat_map<not_null<Main::Session*>, Chats>();
	const auto i = loaded.find(session);
	if (i != end(loaded)) {
		return i->second;
	}
	session->lifetime().add([=] {
		loaded.remove(session);
	});
	return loaded.emplace(session, Load(session)).first->second;
}

[[nodiscard]] Phrase KindPhrase(Kind kind) {
	switch (kind) {
	case Kind::Saving: return Phrase::ExceptionSaving;
	case Kind::Reading: return Phrase::ExceptionReading;
	case Kind::Typing: return Phrase::ExceptionTyping;
	}
	Unexpected("Kind in Exceptions::KindPhrase.");
}

[[nodiscard]] Phrase ChoicePhrase(Kind kind, Choice choice) {
	if (choice == Choice::Default) {
		return Phrase::ExceptionDefault;
	}
	const auto never = (choice == Choice::Never);
	switch (kind) {
	case Kind::Saving:
		return never
			? Phrase::ExceptionSavingNever
			: Phrase::ExceptionSavingAlways;
	case Kind::Reading:
		return never
			? Phrase::ExceptionReadingNever
			: Phrase::ExceptionReadingAlways;
	case Kind::Typing:
		return never
			? Phrase::ExceptionTypingNever
			: Phrase::ExceptionTypingAlways;
	}
	Unexpected("Kind in Exceptions::ChoicePhrase.");
}

[[nodiscard]] const style::icon *KindIcon(Kind kind) {
	switch (kind) {
	case Kind::Saving: return &st::menuIconDownload;
	case Kind::Reading: return &st::menuIconMarkRead;
	case Kind::Typing: return &st::menuIconEdit;
	}
	Unexpected("Kind in Exceptions::KindIcon.");
}

} // namespace

Choice Get(not_null<Main::Session*> session, PeerId peer, Kind kind) {
	const auto &chats = Loaded(session);
	const auto i = chats.find(peer);
	return (i != end(chats)) ? i->second.get(kind) : Choice::Default;
}

Choice Get(not_null<PeerData*> peer, Kind kind) {
	return peer->isSelf()
		? Choice::Default
		: Get(&peer->session(), peer->id, kind);
}

std::vector<Exception> All(not_null<Main::Session*> session) {
	auto result = std::vector<Exception>();
	for (const auto &[peer, chat] : Loaded(session)) {
		for (const auto kind : { Kind::Saving, Kind::Reading, Kind::Typing }) {
			if (const auto choice = chat.get(kind); choice != Choice()) {
				result.push_back({ peer, kind, choice });
			}
		}
	}
	return result;
}

void Set(not_null<PeerData*> peer, Kind kind, Choice choice) {
	Set(&peer->session(), peer->id, kind, choice);
}

void Set(
		not_null<Main::Session*> session,
		PeerId peer,
		Kind kind,
		Choice choice) {
	auto &chats = Loaded(session);
	auto chat = Chat();
	if (const auto i = chats.find(peer); i != end(chats)) {
		chat = i->second;
	}
	if (chat.get(kind) == choice) {
		return;
	}
	chat.set(kind, choice);
	if (chat.empty()) {
		chats.remove(peer);
	} else {
		chats[peer] = chat;
	}
	Save(session, chats);
	ChangesStream().fire_copy(session);
}

rpl::producer<not_null<Main::Session*>> Changes() {
	return ChangesStream().events();
}

bool Allowed(not_null<PeerData*> peer, Kind kind) {
	if (peer->isSelf()) {
		return false;
	} else if (kind == Kind::Typing) {
		return !peer->isBroadcast() || Data::CanSendAnything(peer);
	}
	return true;
}

void FillMenu(not_null<Ui::PopupMenu*> menu, not_null<PeerData*> peer) {
	const auto weak = base::make_weak(&peer->session());
	const auto peerId = peer->id;
	for (const auto kind : { Kind::Saving, Kind::Reading, Kind::Typing }) {
		if (!Allowed(peer, kind)) {
			continue;
		}
		const auto current = Get(peer, kind);
		auto submenu = std::make_unique<Ui::PopupMenu>(
			menu,
			menu->st());
		for (const auto choice
				: { Choice::Default, Choice::Never, Choice::Always }) {
			submenu->addAction(Text(ChoicePhrase(kind, choice)), [=] {
				if (const auto session = weak.get()) {
					Set(session->data().peer(peerId), kind, choice);
				}
			}, (choice == current) ? &st::mediaPlayerMenuCheck : nullptr);
		}
		menu->addAction(
			Text(KindPhrase(kind))
				+ u": "_q
				+ Text(ChoicePhrase(kind, current)),
			std::move(submenu),
			KindIcon(kind));
	}
}

} // namespace TGHub::Exceptions
