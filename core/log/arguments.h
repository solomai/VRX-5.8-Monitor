// SPDX-License-Identifier: GPL-2.0-only
// The arguments of log::add() on their way to the vrx-log thread. The caller only copies them, and vrx-log makes the text:
// formatting takes longer than everything else the caller does here.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <tuple>
#include <type_traits>

namespace vrx::log {

// For %s: errno in words and as a number, "No space left on device (28)"
struct Error {
    int code;
};

namespace raw {

std::string words(Error error);

template <class T>
constexpr bool kText = std::is_convertible_v<T, const char *>;
template <class T>
constexpr bool kError = std::is_same_v<std::remove_cvref_t<T>, Error>;
template <class T>  // not an enum class: printf would get it without the conversion to int
constexpr bool kNumber = std::is_arithmetic_v<std::remove_cvref_t<T>> || (std::is_enum_v<std::remove_cvref_t<T>> && std::is_convertible_v<T, long long>);

// A string is copied whole: by the time vrx-log looks at it, the original is gone
template <class T>
size_t size(const T &value) {
    if constexpr (kText<T>) {
        const char *const text = value;
        return std::strlen(text ? text : "(null)") + 1;
    } else {
        return sizeof value;
    }
}
template <class T>
void save(char *&to, size_t size, const T &value) {
    if constexpr (kText<T>) {
        const char *const text = value;
        std::memcpy(to, text ? text : "(null)", size);
        to[size - 1] = 0;
    } else {
        std::memcpy(to, &value, size);
    }
    to += size;
}
template <class T>
auto load(const char *&from) {
    if constexpr (kText<T>) {
        const char *const text = from;
        from += std::strlen(text) + 1;
        return text;
    } else {
        T value;
        std::memcpy(&value, from, sizeof value), from += sizeof value;
        if constexpr (kError<T>) return words(value);
        else return value;
    }
}
template <class T>
auto printed(const T &value) {
    if constexpr (std::is_same_v<T, std::string>) return value.c_str();
    else return value;
}

template <class... T>
void append(std::string &out, const char *format, const T &...value) {
    if constexpr (sizeof...(T) == 0) {
        out += format;
    } else {
        const int length = std::snprintf(nullptr, 0, format, value...);
        if (length <= 0) return;
        const size_t before = out.size();
        out.resize(before + static_cast<size_t>(length) + 1);  // snprintf also writes a zero
        std::snprintf(&out[before], static_cast<size_t>(length) + 1, format, value...);
        out.pop_back();
    }
}

// Appends the ready text. Each set of types gets its own, and the queue carries a pointer to it
using Print = void (*)(const char *format, const char *data, std::string &out);
template <class... A>
void print(const char *format, [[maybe_unused]] const char *data, std::string &out) {
    const std::tuple<decltype(load<A>(data))...> all{load<A>(data)...};  // in braces the order is from left to right
    std::apply([&](const auto &...value) { append(out, format, printed(value)...); }, all);
}

// A place in the queue. data is nullptr: the log is not open or the queue is full, the line is not needed
struct Place {
    char *data = nullptr;
    void *slot = nullptr;
    uint64_t at = 0;
};
Place take(size_t size, const char *format, Print print, bool driver);  // driver: not our line, see stream() in log.h
void give(const Place &place);
bool ours(std::FILE *to);  // is it stream()?

template <class... A>
void send(bool driver, const char *format, const A &...args) {
    // The sizes before a place in the queue: a bad pointer fails here, and not where others wait for the line
    const size_t sizes[] = {0, size<std::decay_t<const A &>>(args)...};
    size_t all = 0;
    for (const size_t one : sizes) all += one;
    const Place place = take(all, format, print<std::decay_t<const A &>...>, driver);
    if (!place.data) return;
    [[maybe_unused]] char *to = place.data;
    [[maybe_unused]] size_t k = 1;
    (save<std::decay_t<const A &>>(to, sizes[k++], args), ...);
    give(place);
}

}  // namespace raw

// A printf format that the compiler checks against the arguments: how many and of what type. Only a literal will do, since
// vrx-log reads it later
template <class... A>
class Format {
public:
    template <size_t N>
    consteval Format(const char (&text)[N]) : text(text) {
        size_t n = 0;
        for (size_t at = 0; at + 1 < N; at++) {
            if (text[at] != '%') continue;
            if (sizeof...(A) == 0) throw "a text without arguments is written as it is, so no % in it";
            if (text[++at] == '%') continue;
            while (among(text[at], "-+ #0123456789.")) at++;
            int longs = 0;
            bool wide = false;
            for (; among(text[at], "lz"); at++) longs += text[at] == 'l', wide = wide || text[at] == 'z';
            const size_t bytes = wide ? sizeof(size_t) : longs == 0 ? sizeof(int) : longs == 1 ? sizeof(long) : sizeof(long long);
            if (longs > 2 || (wide && longs) || !fits(n++, text[at], bytes, longs || wide)) throw "an argument does not match its place in the format";
        }
        if (n != sizeof...(A)) throw "the format and the arguments differ in number";
    }
    const char *const text;

private:
    static constexpr bool among(char c, const char *all) {
        for (; *all; all++)
            if (*all == c) return true;
        return false;
    }
    template <class T>
    static constexpr bool fits_one(char kind, size_t bytes, bool exact) {
        if constexpr (raw::kNumber<T> && !std::is_floating_point_v<std::remove_cvref_t<T>>)
            return among(kind, "diuxX") ? (exact ? sizeof(T) == bytes : sizeof(T) <= bytes) : kind == 'c' && !exact && sizeof(T) <= sizeof(int);
        else if constexpr (raw::kNumber<T>) return among(kind, "feg") && !exact && sizeof(T) <= sizeof(double);
        else return kind == 's' && !exact;  // %ls is another type of string
    }
    static constexpr bool fits(size_t n, [[maybe_unused]] char kind, [[maybe_unused]] size_t bytes, [[maybe_unused]] bool exact) {
        size_t k = 0;
        return (false || ... || (k++ == n && fits_one<A>(kind, bytes, exact)));
    }
    static_assert((true && ... && (raw::kNumber<A> || raw::kText<A> || raw::kError<A>)), "a number, an enum, a C string or log::Error");
};

}  // namespace vrx::log
