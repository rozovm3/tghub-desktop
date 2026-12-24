/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "tghub/tghub_saving.h"

#include "data/data_channel.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "tghub/tghub_exceptions.h"

#include <QtCore/QDataStream>

namespace TGHub::Saving {
namespace {

constexpr auto kSettingsKey = std::string_view("tghub_saving");
constexpr auto kVersion = qint32(1);

[[nodiscard]] rpl::event_stream<not_null<Main::Session*>> &Changes() {
	static auto result = rpl::event_stream<not_null<Main::Session*>>();
	return result;
}

[[nodiscard]] bool Has(Flags flags, Flag flag) {
	return (flags & flag) != 0;
}

} // namespace

int Settings::retention(Kind kind) const {
	switch (kind) {
	case Kind::Private: return retentionPrivate;
	case Kind::Groups: return retentionGroups;
	case Kind::Channels: return retentionChannels;
	}
	Unexpected("Kind in Saving::Settings::retention.");
}

void Settings::setRetention(Kind kind, int days) {
	switch (kind) {
	case Kind::Private: retentionPrivate = days; return;
	case Kind::Groups: retentionGroups = days; return;
	case Kind::Channels: retentionChannels = days; return;
	}
	Unexpected("Kind in Saving::Settings::setRetention.");
}

Settings Get(not_null<Main::Session*> session) {
	auto result = Settings();
	const auto data = session->local().readPref<QByteArray>(
		kSettingsKey,
		QByteArray());
	if (data.isEmpty()) {
		return result;
	}
	auto stream = QDataStream(data);
	auto version = qint32();
	auto flags = quint32();
	auto deletedLabel = QString();
	auto editedLabel = QString();
	auto retentionPrivate = qint32();
	auto retentionGroups = qint32();
	auto retentionChannels = qint32();
	stream
		>> version
		>> flags
		>> deletedLabel
		>> editedLabel
		>> retentionPrivate
		>> retentionGroups
		>> retentionChannels;
	if (version != kVersion || stream.status() != QDataStream::Ok) {
		return result;
	}
	result.flags = Flags::from_raw(flags);
	result.deletedLabel = deletedLabel;
	result.editedLabel = editedLabel;
	result.retentionPrivate = std::max(retentionPrivate, 0);
	result.retentionGroups = std::max(retentionGroups, 0);
	result.retentionChannels = std::max(retentionChannels, 0);
	return result;
}

rpl::producer<Settings> Value(not_null<Main::Session*> session) {
	return rpl::single(
		Get(session)
	) | rpl::then(Changes().events(
	) | rpl::filter([=](not_null<Main::Session*> changed) {
		return (changed == session);
	}) | rpl::map([=] {
		return Get(session);
	}));
}

void Set(not_null<Main::Session*> session, const Settings &settings) {
	if (Get(session) == settings) {
		return;
	}
	auto data = QByteArray();
	{
		auto stream = QDataStream(&data, QIODevice::WriteOnly);
		stream
			<< kVersion
			<< quint32(settings.flags.value())
			<< settings.deletedLabel
			<< settings.editedLabel
			<< qint32(settings.retentionPrivate)
			<< qint32(settings.retentionGroups)
			<< qint32(settings.retentionChannels);
	}
	session->local().writePref<QByteArray>(kSettingsKey, data);
	Changes().fire_copy(session);
}

Kind KindOf(not_null<PeerData*> peer) {
	return peer->isUser()
		? Kind::Private
		: peer->isBroadcast()
		? Kind::Channels
		: Kind::Groups;
}

// The general settings, without the exception of the chat.
[[nodiscard]] bool SavesDeletedByDefault(
		not_null<PeerData*> peer,
		std::optional<Kind> kind) {
	const auto flags = Get(&peer->session()).flags;
	if (!Has(flags, Flag::Deleted)) {
		return false;
	} else if (const auto user = peer->asUser(); user && user->isBot()) {
		return Has(flags, Flag::Bots) && Has(flags, Flag::DeletedPrivate);
	} else if (!kind) {
		return true;
	}
	switch (*kind) {
	case Kind::Private: return Has(flags, Flag::DeletedPrivate);
	case Kind::Groups: return Has(flags, Flag::DeletedGroups);
	case Kind::Channels: return Has(flags, Flag::DeletedChannels);
	}
	Unexpected("Kind in Saving::SavesDeleted.");
}

[[nodiscard]] bool SavesEditsByDefault(
		not_null<PeerData*> peer,
		std::optional<Kind> kind) {
	const auto flags = Get(&peer->session()).flags;
	if (!Has(flags, Flag::Edits)) {
		return false;
	} else if (const auto user = peer->asUser(); user && user->isBot()) {
		return Has(flags, Flag::Bots) && Has(flags, Flag::EditsPrivate);
	} else if (!kind) {
		return true;
	}
	switch (*kind) {
	case Kind::Private: return Has(flags, Flag::EditsPrivate);
	case Kind::Groups: return Has(flags, Flag::EditsGroups);
	case Kind::Channels: return Has(flags, Flag::EditsChannels);
	}
	Unexpected("Kind in Saving::SavesEdits.");
}

[[nodiscard]] Exceptions::Choice Exception(not_null<PeerData*> peer) {
	return Exceptions::Get(peer, Exceptions::Kind::Saving);
}

bool SavesDeleted(not_null<PeerData*> peer) {
	return SavesDeleted(peer, KindOf(peer));
}

bool KeepsForMe(not_null<PeerData*> peer) {
	return KeepsForMe(peer, KindOf(peer));
}

bool SavesEdits(not_null<PeerData*> peer) {
	return SavesEdits(peer, KindOf(peer));
}

bool SavesDeleted(not_null<PeerData*> peer, std::optional<Kind> kind) {
	switch (Exception(peer)) {
	case Exceptions::Choice::Never: return false;
	case Exceptions::Choice::Always: return true;
	case Exceptions::Choice::Default: break;
	}
	return SavesDeletedByDefault(peer, kind);
}

bool KeepsForMe(not_null<PeerData*> peer, std::optional<Kind> kind) {
	return (Exception(peer) == Exceptions::Choice::Always)
		|| SavesDeletedByDefault(peer, kind);
}

bool SavesEdits(not_null<PeerData*> peer, std::optional<Kind> kind) {
	switch (Exception(peer)) {
	case Exceptions::Choice::Never: return false;
	case Exceptions::Choice::Always: return true;
	case Exceptions::Choice::Default: break;
	}
	return SavesEditsByDefault(peer, kind);
}

bool SavesMedia(not_null<PeerData*> peer) {
	const auto flags = Get(&peer->session()).flags;
	if (!Has(flags, Flag::Media)) {
		return false;
	} else if (Exception(peer) == Exceptions::Choice::Always) {
		return true;
	} else if (peer->isUser()) {
		return Has(flags, Flag::MediaPrivate);
	}
	const auto channel = peer->asChannel();
	const auto isPublic = channel && channel->isPublic();
	if (peer->isBroadcast()) {
		return Has(
			flags,
			isPublic ? Flag::MediaPublicChannels : Flag::MediaPrivateChannels);
	}
	return Has(
		flags,
		isPublic ? Flag::MediaPublicGroups : Flag::MediaPrivateGroups);
}

} // namespace TGHub::Saving
