/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

struct TextWithEntities;

namespace TGHub {

// Our own strings, Russian and English. Telegram's server language packs
// don't know our keys, so they are not in lang.strings.
enum class Phrase {
	GhostMode,
	DontReadMessages,
	DontReadStories,
	DontSendOnline,
	DontSendTyping,
	GhostModeAbout,
	ReadUntil,
	SendOfflineAfterOnline,
	LockHint,
	ReadAfterAction,
	ReadAfterActionAbout,
	UseScheduledMessages,
	UseScheduledMessagesAbout,
	SendWithoutSound,
	SendWithoutSoundNever,
	SendWithoutSoundInGhostMode,
	SendWithoutSoundAlways,
	SuggestForStories,
	SuggestForStoriesAbout,
	TurnGhostModeOn,
	TurnGhostModeOff,
	StoryPromptText,
	StoryPromptHide,
	StoryPromptView,
	AppIcon,
	AppIconDefault,
	AppIconStreaks,
	AppIconAbout,
	IntroAbout,
	AboutText,
	HideReadLocally,
	HideReadLocallyAbout,
};

[[nodiscard]] QString Text(Phrase phrase);
[[nodiscard]] rpl::producer<QString> Value(Phrase phrase);

// "Unofficial Telegram client based on the Telegram API", with the link.
[[nodiscard]] rpl::producer<TextWithEntities> AboutText();

} // namespace TGHub
