/*
This file is part of TGHub, an unofficial client
based on the official Telegram Desktop source.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QStringDecoder>

#include <array>
#include <concepts>
#include <cstdint>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

// The one encoding of the TGHub Sync core: the subset of deterministic CBOR
// described in docs/engine.md of tghub-sync-core. The reader accepts exactly
// what the writer produces and never trusts a length it has not checked.
namespace TGHub::Sync {

// Nothing: an empty array.
struct Unit {
	friend inline bool operator==(const Unit&, const Unit&) = default;
};

template <std::size_t Size>
using Fixed = std::array<std::uint8_t, Size>;

// One variant of a union: "[Number, value]".
template <int Number, typename Value>
struct Case {
	static constexpr auto kNumber = Number;

	Value value = {};

	friend inline bool operator==(const Case&, const Case&) = default;
};

class Writer final {
public:
	void uint(std::uint64_t value) {
		head(0, value);
	}
	void bytes(const char *data, qsizetype size) {
		head(2, std::uint64_t(size));
		_out.append(data, size);
	}
	void text(const QString &value) {
		const auto utf = value.toUtf8();
		head(3, std::uint64_t(utf.size()));
		_out.append(utf);
	}
	void array(std::uint64_t size) {
		head(4, size);
	}
	void null() {
		_out.append('\xF6');
	}
	[[nodiscard]] QByteArray finish() {
		return std::move(_out);
	}

private:
	void head(int major, std::uint64_t value) {
		const auto put = [&](int info, int size) {
			_out.append(char((major << 5) | info));
			while (size--) {
				_out.append(char((value >> (size * 8)) & 0xFF));
			}
		};
		if (value < 24) {
			put(int(value), 0);
		} else if (value <= 0xFFULL) {
			put(24, 1);
		} else if (value <= 0xFFFFULL) {
			put(25, 2);
		} else if (value <= 0xFFFFFFFFULL) {
			put(26, 4);
		} else {
			put(27, 8);
		}
	}

	QByteArray _out;

};

// Every method returns false on malformed input; the caller stops then.
class Reader final {
public:
	explicit Reader(const QByteArray &input)
	: _data(input.constData())
	, _left(input.size()) {
	}

	[[nodiscard]] bool uint(std::uint64_t &value) {
		return head(0, value);
	}
	[[nodiscard]] bool bytes(const char *&data, qsizetype &size) {
		return piece(2, data, size);
	}
	[[nodiscard]] bool text(QString &value) {
		auto data = (const char*)nullptr;
		auto size = qsizetype();
		if (!piece(3, data, size)) {
			return false;
		}
		auto decoder = QStringDecoder(
			QStringDecoder::Utf8,
			QStringConverter::Flag::Stateless
				| QStringConverter::Flag::ConvertInitialBom);
		value = decoder.decode(QByteArrayView(data, size));
		return !decoder.hasError();
	}

	// Every item takes at least a byte: a longer array can't be here.
	[[nodiscard]] bool array(std::uint64_t &size) {
		return head(4, size) && (size <= std::uint64_t(_left));
	}
	[[nodiscard]] bool tuple(std::uint64_t size) {
		auto found = std::uint64_t();
		return array(found) && (found == size);
	}

	// Consumes a null if it is next.
	[[nodiscard]] bool null() {
		if (_left > 0 && std::uint8_t(*_data) == 0xF6) {
			advance(1);
			return true;
		}
		return false;
	}
	[[nodiscard]] bool finished() const {
		return !_left;
	}

private:
	void advance(qsizetype size) {
		_data += size;
		_left -= size;
	}
	[[nodiscard]] bool head(int major, std::uint64_t &value) {
		if (_left < 1) {
			return false;
		}
		const auto first = std::uint8_t(*_data);
		const auto info = first & 0x1F;
		if ((first >> 5) != major) {
			return false;
		}
		advance(1);
		if (info < 24) {
			value = std::uint64_t(info);
			return true;
		} else if (info > 27) {
			return false;
		}
		const auto size = 1 << (info - 24);
		if (_left < size) {
			return false;
		}
		value = 0;
		for (auto i = 0; i != size; ++i) {
			value = (value << 8) | std::uint8_t(_data[i]);
		}
		advance(size);
		const auto least = (size == 1)
			? std::uint64_t(24)
			: (std::uint64_t(1) << (size * 4));
		return (value >= least);
	}
	[[nodiscard]] bool piece(
			int major,
			const char *&data,
			qsizetype &size) {
		auto length = std::uint64_t();
		if (!head(major, length) || length > std::uint64_t(_left)) {
			return false;
		}
		data = _data;
		size = qsizetype(length);
		advance(size);
		return true;
	}

	const char *_data = nullptr;
	qsizetype _left = 0;

};

// A structure lists its fields in the order of the format:
// static auto Fields(auto &self) { return std::tie(self.a, self.b); }
template <typename Type>
concept Structure = requires(Type &value) {
	Type::Fields(value);
};

// An enum tells its values apart from other numbers: bool Known(Type).
template <typename Type>
concept Code = std::is_enum_v<Type> && requires(Type value) {
	{ Known(value) } -> std::convertible_to<bool>;
};

inline void Write(Writer &w, bool value) {
	w.uint(value ? 1 : 0);
}
inline void Write(Writer &w, std::uint32_t value) {
	w.uint(value);
}
inline void Write(Writer &w, std::uint64_t value) {
	w.uint(value);
}
inline void Write(Writer &w, const QString &value) {
	w.text(value);
}
inline void Write(Writer &w, const QByteArray &value) {
	w.bytes(value.constData(), value.size());
}
inline void Write(Writer &w, Unit) {
	w.array(0);
}
template <std::size_t Size>
void Write(Writer &w, const Fixed<Size> &value) {
	w.bytes(reinterpret_cast<const char*>(value.data()), Size);
}
template <Code Type>
void Write(Writer &w, Type value) {
	w.uint(std::uint64_t(value));
}
template <typename Type>
void Write(Writer &w, const std::optional<Type> &value);
template <typename Type>
void Write(Writer &w, const std::vector<Type> &value);
template <int ...Numbers, typename ...Values>
void Write(Writer &w, const std::variant<Case<Numbers, Values>...> &value);
template <Structure Type>
void Write(Writer &w, const Type &value);

template <typename Type>
void Write(Writer &w, const std::optional<Type> &value) {
	if (value) {
		Write(w, *value);
	} else {
		w.null();
	}
}
template <typename Type>
void Write(Writer &w, const std::vector<Type> &value) {
	w.array(value.size());
	for (const auto &item : value) {
		Write(w, item);
	}
}
template <int ...Numbers, typename ...Values>
void Write(Writer &w, const std::variant<Case<Numbers, Values>...> &value) {
	w.array(2);
	std::visit([&](const auto &one) {
		w.uint(std::uint64_t(one.kNumber));
		Write(w, one.value);
	}, value);
}
template <Structure Type>
void Write(Writer &w, const Type &value) {
	std::apply([&](const auto &...fields) {
		w.array(sizeof...(fields));
		(Write(w, fields), ...);
	}, Type::Fields(value));
}

[[nodiscard]] inline bool Read(Reader &r, bool &value) {
	auto number = std::uint64_t();
	if (!r.uint(number) || number > 1) {
		return false;
	}
	value = (number == 1);
	return true;
}
[[nodiscard]] inline bool Read(Reader &r, std::uint32_t &value) {
	auto number = std::uint64_t();
	if (!r.uint(number) || number > 0xFFFFFFFFULL) {
		return false;
	}
	value = std::uint32_t(number);
	return true;
}
[[nodiscard]] inline bool Read(Reader &r, std::uint64_t &value) {
	return r.uint(value);
}
[[nodiscard]] inline bool Read(Reader &r, QString &value) {
	return r.text(value);
}
[[nodiscard]] inline bool Read(Reader &r, QByteArray &value) {
	auto data = (const char*)nullptr;
	auto size = qsizetype();
	if (!r.bytes(data, size)) {
		return false;
	}
	value = QByteArray(data, size);
	return true;
}
[[nodiscard]] inline bool Read(Reader &r, Unit&) {
	return r.tuple(0);
}
template <std::size_t Size>
[[nodiscard]] bool Read(Reader &r, Fixed<Size> &value) {
	auto data = (const char*)nullptr;
	auto size = qsizetype();
	if (!r.bytes(data, size) || size != qsizetype(Size)) {
		return false;
	}
	std::copy(data, data + size, reinterpret_cast<char*>(value.data()));
	return true;
}
template <Code Type>
[[nodiscard]] bool Read(Reader &r, Type &value) {
	auto number = std::uint64_t();
	if (!r.uint(number) || number > 0xFFULL) {
		return false;
	}
	value = Type(number);
	return Known(value);
}
template <typename Type>
[[nodiscard]] bool Read(Reader &r, std::optional<Type> &value);
template <typename Type>
[[nodiscard]] bool Read(Reader &r, std::vector<Type> &value);
template <int ...Numbers, typename ...Values>
[[nodiscard]] bool Read(
	Reader &r,
	std::variant<Case<Numbers, Values>...> &value);
template <Structure Type>
[[nodiscard]] bool Read(Reader &r, Type &value);

template <typename Type>
[[nodiscard]] bool Read(Reader &r, std::optional<Type> &value) {
	if (r.null()) {
		value = std::nullopt;
		return true;
	}
	return Read(r, value.emplace());
}
template <typename Type>
[[nodiscard]] bool Read(Reader &r, std::vector<Type> &value) {
	auto size = std::uint64_t();
	if (!r.array(size)) {
		return false;
	}
	value.clear();
	for (; size != 0; --size) {
		if (!Read(r, value.emplace_back())) {
			return false;
		}
	}
	return true;
}
template <int ...Numbers, typename ...Values>
[[nodiscard]] bool Read(
		Reader &r,
		std::variant<Case<Numbers, Values>...> &value) {
	auto number = std::uint64_t();
	if (!r.tuple(2) || !r.uint(number)) {
		return false;
	}
	auto good = false;
	const auto attempt = [&]<int Number, typename Value>(
			std::type_identity<Case<Number, Value>>) {
		if (number != std::uint64_t(Number)) {
			return false;
		}
		auto one = Case<Number, Value>();
		good = Read(r, one.value);
		value = std::move(one);
		return true;
	};
	const auto known = (attempt(
		std::type_identity<Case<Numbers, Values>>()) || ...);
	return known && good;
}
template <Structure Type>
[[nodiscard]] bool Read(Reader &r, Type &value) {
	return std::apply([&](auto &...fields) {
		return r.tuple(sizeof...(fields)) && (Read(r, fields) && ...);
	}, Type::Fields(value));
}

template <typename Type>
[[nodiscard]] QByteArray Encode(const Type &value) {
	auto w = Writer();
	Write(w, value);
	return w.finish();
}

template <typename Type>
[[nodiscard]] std::optional<Type> Decode(const QByteArray &bytes) {
	auto r = Reader(bytes);
	auto result = std::optional<Type>(std::in_place);
	if (!Read(r, *result) || !r.finished()) {
		return std::nullopt;
	}
	return result;
}

} // namespace TGHub::Sync
