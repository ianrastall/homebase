#include <chesscore/source_game.hpp>

#include "game/board_position.hpp"
#include "pgn.hpp"
#include "source_tags.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace chesscore {
namespace {

using namespace detail;
using Kind = MoveAnnotation::Kind;

bool is_space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

// Where the move number before a SAN begins. `floor` is the end of the previous token.
std::size_t number_begin(std::string_view text, std::size_t san, std::size_t floor)
{
    auto begin = san;
    auto i = san;
    while (true) {
        const auto end = i;
        while (i > floor && ((text[i - 1] >= '0' && text[i - 1] <= '9') || text[i - 1] == '.')) --i;
        if (i != end) begin = i;
        else if (end != san && !is_space(text[end])) return begin;
        const auto blank = i;
        while (i > floor && is_space(text[i - 1])) --i;
        if (i == blank) return begin;
    }
}

std::string move_number(const PreviewPosition& position)
{
    return std::to_string(position.move_number) + (position.white_to_move ? "... " : ". ");
}

// The end of a move with its NAGs, which do not interrupt a line.
std::size_t symbols_end(const SourceMove& move)
{
    auto end = move.san.end;
    for (const auto& note : move.after) {
        if (note.kind != Kind::nag) break;
        end = note.span.end;
    }
    return end;
}

// Black's next move needs its number once something stands before it.
void number_next(const SourceGame& game, std::size_t move, std::vector<SourceEdit>& edits)
{
    const auto& node = game.moves[move];
    if (node.children.empty()) return;
    const auto& next = game.moves[node.children.front()];
    if (next.position.white_to_move && next.begin == next.san.begin && node.tail == symbols_end(node))
        edits.push_back({{next.begin, next.begin}, move_number(next.position)});
}

// Removes a span with one space beside it, when that space would be left over. At the start of a line it is the
// space after the span, so that the empty line after the tags stays.
SourceEdit removal(std::string_view text, SourceSpan span)
{
    const bool ended = span.end == text.size();
    const bool spaced = span.begin > 0 && (text[span.begin - 1] == ' ' || text[span.begin - 1] == '\t');
    if (spaced && (ended || is_space(text[span.end]) || text[span.end] == ')')) --span.begin;
    else if (!spaced && !ended && is_space(text[span.end])) ++span.end;
    return {span, {}};
}

std::expected<void, std::string> editable(const SourceGame& game, std::size_t move)
{
    if (game.problem) return std::unexpected("fix the problem in the source first");
    if (move >= game.moves.size()) return std::unexpected("there is no such move");
    return {};
}

// Where the token that stopped the reader begins.
std::size_t problem_begin(std::string_view text, std::size_t offset, std::size_t read)
{
    if (offset == text.size()) {
        // An unclosed comment runs to the end.
        while (read < text.size() && is_space(text[read])) ++read;
        if (read < text.size() && text[read] == '{') return read;
    }
    while (offset > read && !is_space(text[offset - 1])) --offset;
    return offset;
}

bool is_result(std::string_view text)
{
    return text == "*" || text == "1-0" || text == "0-1" || text == "1/2-1/2";
}

}

std::size_t SourceGame::move_at(std::size_t offset) const
{
    const auto after = std::ranges::upper_bound(anchors, offset, {}, &std::pair<std::size_t, std::size_t>::first);
    return after == anchors.begin() ? 0 : (after - 1)->second;
}

SourceGame read_source_game(std::string_view text, std::stop_token stop)
{
    SourceGame source;
    for_each_tag(text, [&source](const RawTag& tag) {
        source.tags.push_back({std::string(tag.name), unescaped(tag.value), tag.span, tag.value_span});
    });

    Game game;
    PgnReader reader(text, PgnEncoding::utf8, true, true);
    try {
        if (!reader.read(game)) source.problem = {0, "the game is empty"};
        else if (reader.offset() != text.size()) source.problem = {reader.offset(), "text after the end of the game"};
    } catch (const std::exception& error) {
        const auto read = game.events.empty() ? 0 : game.events.back().end;
        source.problem = {problem_begin(text, std::min(reader.offset(), text.size()), read), error.what()};
    }
    if (game.result_end != 0) {
        const auto length = result_text(game.result).size();
        source.result = {game.result_end - length, game.result_end};
    } else {
        game.result_index = static_cast<std::uint32_t>(game.events.size());
    }
    const auto first_text = source.tags.empty() ? 0 : source.tags.back().span.end;

    std::size_t at = first_text;
    try {
        Replay replay(game.tags);
        source.chess960 = is_chess960(normalized_variant(tag(game.tags, "Variant")));
        source.moves.push_back({.position = preview_position(replay.board())});
        struct Branch {
            std::size_t anchor;
            std::size_t begin;
            std::size_t first = 0;
            std::vector<SourceNote> prefix;
        };
        std::vector<Branch> branches;
        std::size_t current = 0;
        std::size_t floor = 0;
        for (std::uint32_t i = 0; i < game.result_index; ++i) {
            if ((i & 255) == 0 && stop.stop_requested()) return {};
            auto& event = game.events[i];
            const std::size_t end = event.end;
            if (end > first_text) floor = std::max(floor, first_text);
            at = floor;
            switch (event.kind) {
            case EventKind::move: {
                const auto san = end - event.text.size();
                at = san;
                const bool null = event.text == "Z0" || event.text == "--";
                const auto move = null ? chess::Move(chess::Move::NULL_MOVE) : chess::uci::parseSan(replay.board(), event.text);
                if (!replay.legal(move)) throw std::runtime_error("illegal move: " + event.text);
                const auto id = source.moves.size();
                SourceMove node{.position = advance_preview(replay, move), .parent = current,
                    .begin = number_begin(text, san, floor), .san = {san, end}, .tail = end};
                if (!branches.empty() && branches.back().first == 0) {
                    auto& branch = branches.back();
                    branch.first = id;
                    node.before = std::move(branch.prefix);
                    node.variation = {branch.begin, 0};
                }
                source.moves[current].children.push_back(id);
                source.moves.push_back(std::move(node));
                source.anchors.emplace_back(source.moves.back().begin, id);
                current = id;
                break;
            }
            case EventKind::branch:
                at = end - 1;
                replay.branch();
                branches.push_back({current, end - 1, 0, {}});
                current = source.moves[current].parent;
                source.anchors.emplace_back(end, current);
                break;
            case EventKind::end_branch: {
                at = end - 1;
                replay.end_branch();
                const auto& branch = branches.back();
                source.moves[branch.first].variation.end = end;
                current = branch.anchor;
                source.moves[current].tail = end;
                source.anchors.emplace_back(end, current);
                branches.pop_back();
                break;
            }
            default: {
                const bool nag = event.kind == EventKind::nag;
                std::size_t begin = end;
                if (nag) {
                    const auto glyph = [&](std::size_t position) { return text[position] == '!' || text[position] == '?'; };
                    if (glyph(end - 1)) begin = end - (end >= 2 && end - 1 > floor && glyph(end - 2) ? 2 : 1);
                    else while (text[--begin] != '$') {}
                } else if (event.kind == EventKind::comment) {
                    begin = end - event.text.size() - 2;
                } else {
                    begin = text.find(';', floor);
                }
                const auto kind = nag ? Kind::nag : event.kind == EventKind::comment ? Kind::comment : Kind::line_comment;
                SourceNote note{kind, std::move(event.text), event.value, {begin, end}};
                if (!branches.empty() && branches.back().first == 0) {
                    branches.back().prefix.push_back(std::move(note));
                } else {
                    auto& node = source.moves[current];
                    node.after.push_back(std::move(note));
                    if (current != 0 || end > first_text) node.tail = end;
                }
                break;
            }
            }
            floor = end;
        }
        if (!branches.empty() && !source.problem) source.problem = {text.size(), "a variation is not closed"};
    } catch (const std::exception& error) {
        // A chess problem lies before the point where reading stopped.
        source.problem = {at, error.what()};
    }
    return source;
}

std::string apply_change(std::string_view text, const SourceChange& change)
{
    std::string result;
    std::size_t copied = 0;
    for (const auto& edit : change.edits) {
        result.append(text, copied, edit.span.begin - copied);
        result += edit.text;
        copied = edit.span.end;
    }
    result.append(text, copied);
    return result;
}

std::expected<SourceChange, BoardMoveError> play_source_move(
    std::string_view text, const SourceGame& game, std::size_t move, int from, int to, char promotion)
{
    if (game.problem || move >= game.moves.size()) return std::unexpected(BoardMoveError::illegal);
    const auto& parent = game.moves[move];
    const auto played = board_move(parent.position.fen, game.chess960, from, to, promotion);
    if (!played) return std::unexpected(played.error());
    const auto& position = played->position;
    for (const auto child : parent.children)
        if (game.moves[child].position.uci == position.uci) return SourceChange{{}, game.moves[child].san.begin};

    const bool black = position.white_to_move;
    if (!parent.children.empty()) {
        const auto main = parent.children.front();
        const auto at = game.moves[main].tail;
        const bool spaced = text[at - 1] == '\n';
        const auto lead = (spaced ? "(" : " (") + move_number(position);
        SourceChange change{{{{at, at}, lead + position.san + ")"}}, at + lead.size()};
        number_next(game, main, change.edits);
        return change;
    }
    if (move == 0 && parent.tail == 0) {
        const auto at = game.result.begin;
        const auto lead = move_number(position);
        return SourceChange{{{{at, at}, lead + position.san + " "}}, at + lead.size()};
    }
    const auto at = parent.tail;
    std::string lead = text[at - 1] == '\n' ? "" : " ";
    if (!black || move == 0 || at != symbols_end(parent)) lead += move_number(position);
    const bool open = at < text.size() && !is_space(text[at]) && text[at] != ')';
    return SourceChange{{{{at, at}, lead + position.san + (open || (at < text.size() && text[at - 1] == '\n') ? " " : "")}}, at + lead.size()};
}

std::string source_comment(const SourceGame& game, std::size_t move)
{
    if (move >= game.moves.size()) return {};
    const auto& notes = game.moves[move].after;
    const auto found = std::ranges::find(notes, Kind::comment, &SourceNote::kind);
    return found == notes.end() ? std::string{} : found->text;
}

std::expected<SourceChange, std::string> set_source_comment(
    std::string_view text, const SourceGame& game, std::size_t move, std::string_view comment)
{
    if (const auto ready = editable(game, move); !ready) return std::unexpected(ready.error());
    if (comment.contains('}')) return std::unexpected("a PGN comment cannot contain a closing brace (})");
    const auto& node = game.moves[move];
    const auto braced = "{" + std::string(comment) + "}";
    const auto found = std::ranges::find(node.after, Kind::comment, &SourceNote::kind);
    if (found != node.after.end()) {
        if (comment.empty()) return SourceChange{{removal(text, found->span)}, move ? node.san.begin : 0};
        return SourceChange{{{found->span, braced}}, move ? node.san.begin : 0};
    }
    if (comment.empty()) return SourceChange{{}, node.san.begin};
    if (move == 0) {
        const auto at = !node.children.empty() ? game.moves[node.children.front()].begin : game.result.begin;
        return SourceChange{{{{at, at}, braced + " "}}, 0};
    }
    const auto at = symbols_end(node);
    SourceChange change{{{{at, at}, " " + braced}}, node.san.begin};
    number_next(game, move, change.edits);
    return change;
}

int source_symbol(const SourceGame& game, std::size_t move)
{
    if (move >= game.moves.size()) return 0;
    for (const auto& note : game.moves[move].after)
        if (note.kind == Kind::nag && note.nag >= 1 && note.nag <= 6) return note.nag;
    return 0;
}

std::expected<SourceChange, std::string> set_source_symbol(
    std::string_view text, const SourceGame& game, std::size_t move, int nag)
{
    if (const auto ready = editable(game, move); !ready) return std::unexpected(ready.error());
    if (move == 0 || nag < 0 || nag > 6) return std::unexpected("select a move first");
    constexpr std::array<std::string_view, 7> glyphs{"", "!", "?", "!!", "??", "!?", "?!"};
    const auto& node = game.moves[move];
    SourceChange change{{}, node.san.begin};
    bool placed = nag == 0;
    for (const auto& note : node.after) {
        if (note.kind != Kind::nag || note.nag < 1 || note.nag > 6) continue;
        const bool glyph = text[note.span.begin] != '$';
        if (!placed) {
            change.edits.push_back({note.span, glyph ? std::string(glyphs[static_cast<std::size_t>(nag)]) : "$" + std::to_string(nag)});
            placed = true;
        } else {
            change.edits.push_back(glyph ? SourceEdit{note.span, {}} : removal(text, note.span));
        }
    }
    if (!placed) change.edits.push_back({{node.san.end, node.san.end}, " $" + std::to_string(nag)});
    return change;
}

std::expected<SourceChange, std::string> delete_source_line(std::string_view text, const SourceGame& game, std::size_t move)
{
    if (const auto ready = editable(game, move); !ready) return std::unexpected(ready.error());
    if (move == 0) return std::unexpected("select a move first");
    const auto& node = game.moves[move];
    const auto focus = node.parent == 0 ? 0 : game.moves[node.parent].san.begin;
    if (node.variation.end != 0) return SourceChange{{removal(text, node.variation)}, focus};
    if (game.moves[node.parent].children.size() > 1) return std::unexpected("this move has variations; delete them first");
    auto last = move;
    while (!game.moves[last].children.empty()) last = game.moves[last].children.front();
    return SourceChange{{removal(text, {node.begin, game.moves[last].tail})}, focus};
}

std::expected<SourceChange, std::string> set_source_tag(
    std::string_view text, const SourceGame& game, std::string_view name, std::string_view value)
{
    if (name.empty() || !std::ranges::all_of(name, [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
        })) return std::unexpected("a tag name can contain only letters, digits and underscores");
    if (value.find_first_of("\r\n") != std::string_view::npos) return std::unexpected("a tag value must be on one line");
    const bool result = name == "Result";
    if (result && !is_result(value)) return std::unexpected("the result must be 1-0, 0-1, 1/2-1/2 or *");
    SourceChange change;
    const auto found = std::ranges::find(game.tags, name, &SourceTag::name);
    if (found != game.tags.end()) {
        if (found->value == value && !result) return change;
        change.edits.push_back({found->value_span, escaped(value)});
    } else {
        const auto place = tag_place(text, name);
        const auto pair = "[" + std::string(name) + " \"" + escaped(value) + "\"]";
        change.edits.push_back({{place.offset, place.offset},
            place.after ? "\n" + pair : pair + (game.tags.empty() ? "\n\n" : "\n")});
    }
    if (result && game.result.end != 0) change.edits.push_back({game.result, std::string(value)});
    change.focus = change.edits.front().span.begin;
    return change;
}

std::expected<SourceChange, std::string> remove_source_tag(std::string_view text, const SourceGame& game, std::string_view name)
{
    const auto found = std::ranges::find(game.tags, name, &SourceTag::name);
    if (found == game.tags.end()) return std::unexpected("there is no such tag");
    auto span = found->span;
    // Take the line break when the tag has its line to itself.
    const bool starts = span.begin == 0 || text[span.begin - 1] == '\n';
    if (starts && span.end < text.size() && text[span.end] == '\r') ++span.end;
    if (starts && span.end < text.size() && text[span.end] == '\n') ++span.end;
    return SourceChange{{{span, {}}}, span.begin};
}

}
