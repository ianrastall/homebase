#pragma once

#include <chesscore/game_editor.hpp>

#include <optional>

namespace chesscore {

// Byte offsets in one game's UTF-8 source text.
struct SourceSpan {
    std::size_t begin = 0;
    std::size_t end = 0;
};

struct SourceTag {
    std::string name;
    std::string value;
    SourceSpan span;       // The whole tag pair with its brackets.
    SourceSpan value_span; // The escaped value between the quotes.
};

struct SourceNote {
    MoveAnnotation::Kind kind;
    std::string text;
    std::uint16_t nag;
    SourceSpan span;
};

struct SourceMove {
    PreviewPosition position;
    std::size_t parent = 0;
    std::vector<std::size_t> children;
    std::size_t begin = 0; // The move number, or the SAN when it has none.
    SourceSpan san;
    std::size_t tail = 0;  // The end of everything attached to the move: its annotations and the variations that replace it.
    SourceSpan variation;  // The parentheses, for the first move of a variation.
    std::vector<SourceNote> before;
    std::vector<SourceNote> after;
};

struct SourceProblem {
    std::size_t offset = 0;
    std::string message;
};

struct SourceGame {
    std::vector<SourceTag> tags;
    std::vector<SourceMove> moves; // The first entry is the starting position. Empty when that is not usable.
    std::vector<std::pair<std::size_t, std::size_t>> anchors; // From an offset on, the text belongs to this move.
    SourceSpan result;
    std::optional<SourceProblem> problem; // The moves before the problem are valid.
    bool chess960 = false;

    // The move whose position holds at an offset.
    [[nodiscard]] std::size_t move_at(std::size_t offset) const;
};

// Reads one game as the importer does, and keeps where everything is. Never fails: errors are in the problem.
[[nodiscard]] SourceGame read_source_game(std::string_view text, std::stop_token stop = {});

struct SourceEdit {
    SourceSpan span;
    std::string text;
};

struct SourceChange {
    std::vector<SourceEdit> edits; // In order and without overlaps. Everything outside them is untouched.
    std::size_t focus = 0;         // Where to go after the edits.
};

[[nodiscard]] std::string apply_change(std::string_view text, const SourceChange& change);

// These need a game without a problem, read from the same text.
// A new move extends the line at its end and otherwise becomes a variation. A recorded move makes no edit.
[[nodiscard]] std::expected<SourceChange, BoardMoveError> play_source_move(
    std::string_view text, const SourceGame& game, std::size_t move, int from, int to, char promotion);
// Replaces the first comment after a move, or adds one. An empty comment removes it.
[[nodiscard]] std::expected<SourceChange, std::string> set_source_comment(
    std::string_view text, const SourceGame& game, std::size_t move, std::string_view comment);
[[nodiscard]] std::string source_comment(const SourceGame& game, std::size_t move);
// Sets one of the move symbols, NAG 1 to 6. Zero removes it. Other NAGs stay.
[[nodiscard]] std::expected<SourceChange, std::string> set_source_symbol(
    std::string_view text, const SourceGame& game, std::size_t move, int nag);
[[nodiscard]] int source_symbol(const SourceGame& game, std::size_t move);
// Deletes a move and what follows it, or a whole variation from its first move.
[[nodiscard]] std::expected<SourceChange, std::string> delete_source_line(
    std::string_view text, const SourceGame& game, std::size_t move);

// Tags can be changed while the moves have a problem. Changing Result also changes the result after the moves.
[[nodiscard]] std::expected<SourceChange, std::string> set_source_tag(
    std::string_view text, const SourceGame& game, std::string_view name, std::string_view value);
[[nodiscard]] std::expected<SourceChange, std::string> remove_source_tag(
    std::string_view text, const SourceGame& game, std::string_view name);

}
