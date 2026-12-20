#pragma once

#include <algorithm>
#include <limits>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace chesscore::detail {

inline bool digit(char c) { return c >= '0' && c <= '9'; }

inline unsigned folded(char c)
{
    return static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
}

inline std::string_view digit_run(std::string_view& text)
{
    const auto end = std::ranges::find_if_not(text, digit);
    const auto length = static_cast<std::size_t>(end - text.begin());
    const auto number = text.substr(0, length);
    text.remove_prefix(length);
    const auto first = number.find_first_not_of('0');
    return first == std::string_view::npos ? std::string_view{} : number.substr(first);
}

inline bool natural_less(std::string_view left, std::string_view right)
{
    while (!left.empty() && !right.empty()) {
        if (digit(left.front()) && digit(right.front())) {
            const auto a = digit_run(left);
            const auto b = digit_run(right);
            if (a.size() != b.size()) return a.size() < b.size();
            if (a != b) return a < b;
        } else {
            const auto a = folded(left.front());
            const auto b = folded(right.front());
            if (a != b) return a < b;
            left.remove_prefix(1);
            right.remove_prefix(1);
        }
    }
    return left.empty() && !right.empty();
}

#ifdef _WIN32
inline std::vector<std::string> windows_sort_keys(std::span<const std::string_view> values, std::stop_token stop)
{
    std::vector<std::string> keys(values.size());
    std::wstring wide;
    std::wstring key;
    constexpr DWORD flags = LCMAP_SORTKEY | NORM_IGNORECASE | SORT_DIGITSASNUMBERS;
    for (std::size_t i = 1; i < values.size(); ++i) {
        if ((i & 32767) == 0 && stop.stop_requested()) throw std::runtime_error("sort cancelled");
        const auto value = values[i];
        wide.resize(value.size());
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            wide.data(), static_cast<int>(wide.size()));
        if (!length) return {};
        const int bytes = LCMapStringEx(LOCALE_NAME_INVARIANT, flags, wide.data(), length, nullptr, 0, nullptr, nullptr, 0);
        if (!bytes) return {};
        key.resize((static_cast<std::size_t>(bytes) + sizeof(wchar_t) - 1) / sizeof(wchar_t));
        if (!LCMapStringEx(LOCALE_NAME_INVARIANT, flags, wide.data(), length, key.data(), bytes, nullptr, nullptr, 0)) {
            return {};
        }
        keys[i].assign(reinterpret_cast<const char*>(key.data()), static_cast<std::size_t>(bytes));
    }
    return keys;
}
#endif

class TextFilter {
public:
    explicit TextFilter(std::string_view needle) : needle_(needle)
    {
#ifdef _WIN32
        const auto non_ascii = [](char c) { return static_cast<unsigned char>(c) >= 128; };
        unicode_ = std::ranges::any_of(needle, non_ascii);
        to_wide(needle, wide_needle_);
#endif
    }

    bool matches(std::string_view text)
    {
        if (needle_.empty()) return true;
        if (std::search(text.begin(), text.end(), needle_.begin(), needle_.end(),
            [](char a, char b) { return folded(a) == folded(b); }) != text.end()) return true;
#ifdef _WIN32
        const auto non_ascii = [](char c) { return static_cast<unsigned char>(c) >= 128; };
        if (!wide_needle_.empty() && (unicode_ || std::ranges::any_of(text, non_ascii)) && to_wide(text, wide_text_)) {
            return FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE, wide_text_.data(),
                static_cast<int>(wide_text_.size()), wide_needle_.data(), static_cast<int>(wide_needle_.size()),
                nullptr, nullptr, nullptr, 0) >= 0;
        }
#endif
        return false;
    }

private:
    std::string_view needle_;
#ifdef _WIN32
    static bool to_wide(std::string_view text, std::wstring& wide)
    {
        if (text.empty() || text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return false;
        wide.resize(text.size());
        const auto length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
            wide.data(), static_cast<int>(wide.size()));
        wide.resize(static_cast<std::size_t>(length));
        return length != 0;
    }

    bool unicode_ = false;
    std::wstring wide_needle_;
    std::wstring wide_text_;
#endif
};

}
