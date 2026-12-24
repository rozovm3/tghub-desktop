/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once
#pragma once

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"

#define CHECK_THAT(...) \
	do { \
		if (!(__VA_ARGS__)) { \
			return QString(u"line %1: "_q).arg(__LINE__) \
				+ QString::fromLatin1(#__VA_ARGS__); \
		} \
	} while (false)
