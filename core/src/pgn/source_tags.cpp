#include "source_tags.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace chesscore::detail {
namespace {

bool is_name(char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

bool is_blank(char c) noexcept { return c == ' ' || (c >= '\t' && c <= '\r'); }

void skip_blanks(std::string_view text, std::size_t& offset) noexcept
{
    while (offset < text.size() && is_blank(text[offset])) ++offset;
}

int roster_place(std::string_view name)
{
    constexpr std::array<std::string_view, 7> roster{"Event", "Site", "Date", "Round", "White", "Black", "Result"};
    return static_cast<int>(std::ranges::find(roster, name) - roster.begin());
}

}

bool LineScanner::starts_tag(std::string_view line) noexcept
{
    std::size_t offset = 0;
    while (offset < line.size() && (line[offset] == ' ' || line[offset] == '\t')) ++offset;
    if (offset == line.size() || line[offset] != '[') return false;
    skip_blanks(line, ++offset);
    return offset < line.size() && is_name(line[offset]);
}

LineScanner::Line LineScanner::next(std::string_view line)
{
    if (!in_comment_) {
        if (line.starts_with('%')) return Line::other;
        if (starts_tag(line)) {
            if (moves_seen_) reset();
            std::size_t offset = 0;
            RawTag tag;
            while (read_tag(line, offset, tag)) {}
            // Moves can follow a tag on its line. A broken tag is not the beginning of the moves.
            skip_blanks(line, offset);
            if (offset < line.size() && line[offset] != '[') movetext(line.substr(offset));
            return Line::tags;
        }
        if (std::ranges::all_of(line, is_blank)) return Line::blank;
    }
    movetext(line);
    return Line::other;
}

void LineScanner::movetext(std::string_view text)
{
    for (std::size_t i = 0; i < text.size();) {
        if (in_comment_) {
            const auto* close = static_cast<const char*>(std::memchr(text.data() + i, '}', text.size() - i));
            if (close == nullptr) return;
            in_comment_ = false;
            i = static_cast<std::size_t>(close - text.data()) + 1;
            continue;
        }
        const auto open = std::find_if(text.begin() + static_cast<std::ptrdiff_t>(i), text.end(), [](char c) { return c == '{' || c == ';'; });
        const auto stop = static_cast<std::size_t>(open - text.begin());
        if (!moves_seen_) moves_seen_ = !std::ranges::all_of(text.substr(i, stop - i), is_blank);
        if (open == text.end() || *open == ';') return;
        in_comment_ = true;
        i = stop + 1;
    }
}

bool read_tag(std::string_view line, std::size_t& offset, RawTag& tag)
{
    auto i = offset;
    skip_blanks(line, i);
    if (i >= line.size() || line[i] != '[') return false;
    const auto begin = i;
    skip_blanks(line, ++i);
    const auto name = i;
    while (i < line.size() && is_name(line[i])) ++i;
    if (i == name) return false;
    tag.name = line.substr(name, i - name);
    skip_blanks(line, i);
    if (i >= line.size() || line[i] != '"') return false;
    const auto value = ++i;
    while (i < line.size() && line[i] != '"' && line[i] != '\n' && line[i] != '\r')
        i += line[i] == '\\' && i + 1 < line.size() && (line[i + 1] == '"' || line[i + 1] == '\\') ? 2 : 1;
    if (i >= line.size() || line[i] != '"') return false;
    tag.value = line.substr(value, i - value);
    tag.value_span = {value, i};
    skip_blanks(line, ++i);
    if (i >= line.size() || line[i] != ']') return false;
    tag.span = {begin, i + 1};
    offset = i + 1;
    return true;
}

std::string unescaped(std::string_view value)
{
    std::string text;
    text.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && i + 1 < value.size() && (value[i + 1] == '"' || value[i + 1] == '\\')) ++i;
        text += value[i];
    }
    return text;
}

std::string escaped(std::string_view value)
{
    std::string text;
    text.reserve(value.size());
    for (const char c : value) {
        if (c == '"' || c == '\\') text += '\\';
        text += c;
    }
    return text;
}

TagPlace tag_place(std::string_view text, std::string_view name)
{
    const int place = roster_place(name);
    std::optional<std::size_t> first;
    std::optional<std::size_t> before;
    for_each_tag(text, [&](const RawTag& tag) {
        if (!first) first = tag.span.begin;
        if (roster_place(tag.name) < place || place == 7) before = tag.span.end;
    });
    if (before) return {*before, true};
    return {first.value_or(0), false};
}

}
