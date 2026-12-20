#pragma once

#include <chesscore/source_game.hpp>

#include <string_view>

namespace chesscore::detail {

// Tracks what a line of PGN is, in the same way for the file index and for one game. Lines drive it because a
// file with errors must still divide into games: a tag at the start of a line always ends the moves before it.
class LineScanner {
public:
    enum class Line { blank, tags, other };

    // Whether a line begins with a tag pair, after spaces.
    [[nodiscard]] static bool starts_tag(std::string_view line) noexcept;

    // Reads one line with its line break.
    [[nodiscard]] Line next(std::string_view line);
    // Starts a new game regardless of an unclosed comment.
    void reset() noexcept { *this = {}; }

    // Moves, a result or other text has been seen, so the next tag begins another game.
    [[nodiscard]] bool moves_seen() const noexcept { return moves_seen_; }
    [[nodiscard]] bool in_comment() const noexcept { return in_comment_; }

private:
    void movetext(std::string_view text);

    bool moves_seen_ = false;
    bool in_comment_ = false;
};

struct RawTag {
    std::string_view name;
    std::string_view value; // Still escaped.
    SourceSpan span;
    SourceSpan value_span;
};

// Reads the tag pair at or after `offset` in a line, and moves `offset` past it. Returns false at anything else.
[[nodiscard]] bool read_tag(std::string_view line, std::size_t& offset, RawTag& tag);
// The escapes undone. The encoding stays as it is.
[[nodiscard]] std::string unescaped(std::string_view value);
[[nodiscard]] std::string escaped(std::string_view value);

// Calls visit(const RawTag&) for the tags before the moves of one game.
template<typename Visit>
void for_each_tag(std::string_view text, Visit visit)
{
    LineScanner scanner;
    for (std::size_t begin = 0; begin < text.size() && !scanner.moves_seen();) {
        const auto found = text.find('\n', begin);
        const auto end = found == std::string_view::npos ? text.size() : found + 1;
        const auto line = text.substr(begin, end - begin);
        if (scanner.next(line) == LineScanner::Line::tags) {
            RawTag tag;
            for (std::size_t offset = 0; read_tag(line, offset, tag);) {
                for (auto* span : {&tag.span, &tag.value_span}) {
                    span->begin += begin;
                    span->end += begin;
                }
                visit(tag);
            }
        }
        begin = end;
    }
}

// Where a tag that the game lacks belongs: in Seven Tag Roster order, or after the last tag.
// `after` holds the insertion's line break placement: true when the text goes after an existing tag.
struct TagPlace {
    std::size_t offset = 0;
    bool after = false;
};
[[nodiscard]] TagPlace tag_place(std::string_view text, std::string_view name);

}
