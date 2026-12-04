#include "pgn.hpp"

#include <algorithm>
#include <charconv>
#include <istream>
#include <ostream>
#include <stdexcept>

namespace chesscore::detail {
namespace {

constexpr int eof = std::char_traits<char>::eof();

bool is_space(int c) noexcept
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

bool is_digit(int c) noexcept
{
    return c >= '0' && c <= '9';
}

bool is_delimiter(int c) noexcept
{
    switch (c) {
    case eof: case '[': case ']': case '{': case '}': case '(': case ')': case ';': case '$': case '"': case '%':
        return true;
    default:
        return is_space(c);
    }
}

bool is_square(std::string_view text) noexcept
{
    return text.size() == 2 && text[0] >= 'a' && text[0] <= 'h' && text[1] >= '1' && text[1] <= '8';
}

bool is_san(std::string_view text) noexcept
{
    if (text.ends_with("++")) {
        text.remove_suffix(2);
    } else if (text.ends_with('+') || text.ends_with('#')) {
        text.remove_suffix(1);
    }
    if (text == "O-O" || text == "O-O-O" || text == "0-0" || text == "0-0-0") {
        return true;
    }
    if (!text.empty() && std::string_view("NBRQ").find(text.back()) != std::string_view::npos) {
        text.remove_suffix(1);
        if (text.ends_with('=')) {
            text.remove_suffix(1);
        }
    }
    if (text.size() < 2 || !is_square(text.substr(text.size() - 2))) {
        return false;
    }
    text.remove_suffix(2);
    if (!text.empty() && std::string_view("NBRQK").find(text.front()) != std::string_view::npos) {
        text.remove_prefix(1);
    }
    if (text.ends_with('x')) {
        text.remove_suffix(1);
    }
    return text.empty() || is_square(text) ||
        (text.size() == 1 && ((text.front() >= 'a' && text.front() <= 'h') || (text.front() >= '1' && text.front() <= '8')));
}

std::size_t utf8_width(std::string_view text) noexcept
{
    const auto first = static_cast<unsigned char>(text.front());
    if (first < 0x80) {
        return 1;
    }
    const unsigned width = first >= 0xf0 ? 4 : first >= 0xe0 ? 3 : 2;
    if (first < 0xc2 || first > 0xf4 || text.size() < width) {
        return 0;
    }
    unsigned value = first & (0x7fu >> width);
    for (unsigned i = 1; i < width; ++i) {
        const auto byte = static_cast<unsigned char>(text[i]);
        if ((byte & 0xc0) != 0x80) {
            return 0;
        }
        value = (value << 6) | (byte & 0x3f);
    }
    const unsigned minimum = width == 4 ? 0x10000 : width == 3 ? 0x800 : 0x80;
    return value >= minimum && value <= 0x10ffff && (value < 0xd800 || value > 0xdfff) ? width : 0;
}

void append_legacy_byte(std::string& output, unsigned value, bool windows1252)
{
    constexpr std::array<unsigned, 32> extensions{
        0x20ac, 0x81, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
        0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8d, 0x017d, 0x8f,
        0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
        0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x9d, 0x017e, 0x0178
    };
    if (windows1252 && value >= 0x80 && value < 0xa0) {
        value = extensions[value - 0x80];
    }
    if (value < 0x80) {
        output += static_cast<char>(value);
    } else if (value < 0x800) {
        output += static_cast<char>(0xc0 | (value >> 6));
        output += static_cast<char>(0x80 | (value & 0x3f));
    } else {
        output += static_cast<char>(0xe0 | (value >> 12));
        output += static_cast<char>(0x80 | ((value >> 6) & 0x3f));
        output += static_cast<char>(0x80 | (value & 0x3f));
    }
}

std::string utf8(std::string text, PgnEncoding encoding)
{
    std::string converted;
    const std::string_view input(text);
    for (std::size_t i = 0; i < input.size();) {
        const auto byte = static_cast<unsigned char>(input[i]);
        const auto width = encoding == PgnEncoding::latin1 ? (byte < 0x80 ? 1u : 0u) : utf8_width(input.substr(i));
        if (width != 0) {
            if (!converted.empty()) {
                converted.append(input.substr(i, width));
            }
            i += width;
        } else {
            if (encoding == PgnEncoding::utf8) {
                throw std::runtime_error("invalid UTF-8 text; choose Latin-1 or mixed UTF-8/Windows-1252 if appropriate");
            }
            if (converted.empty()) {
                converted.reserve(input.size() + 8);
                converted.append(input.substr(0, i));
            }
            append_legacy_byte(converted, byte, encoding == PgnEncoding::mixed_utf8_windows1252);
            ++i;
        }
    }
    return converted.empty() ? std::move(text) : std::move(converted);
}

std::optional<Result> parse_result(std::string_view text)
{
    for (const auto result : {Result::unfinished, Result::white_win, Result::black_win, Result::draw}) {
        if (text == result_text(result)) {
            return result;
        }
    }
    return std::nullopt;
}

std::uint16_t symbolic_nag(std::string_view glyph)
{
    constexpr std::array<std::string_view, 6> glyphs{"!", "?", "!!", "??", "!?", "?!"};
    const auto found = std::ranges::find(glyphs, glyph);
    if (found == glyphs.end()) {
        throw std::runtime_error("unknown annotation glyph: " + std::string(glyph));
    }
    return static_cast<std::uint16_t>(1 + (found - glyphs.begin()));
}

void add_event(Game& game, EventKind kind, std::uint16_t value = 0, std::string text = {})
{
    if (game.events.size() == max_game_events) {
        throw std::runtime_error("game exceeds the event limit");
    }
    game.events.push_back({kind, value, std::move(text)});
}

void read_san(Game& game, std::string_view token)
{
    if (is_digit(token.front())) {
        const auto after_digits = std::ranges::find_if_not(token, is_digit);
        if (after_digits != token.end() && *after_digits == '.') {
            token.remove_prefix(static_cast<std::size_t>(after_digits - token.begin()));
        }
    }
    const auto move_start = token.find_first_not_of('.');
    if (move_start == std::string_view::npos) {
        return;
    }
    token.remove_prefix(move_start);
    const auto annotation = token.find_first_of("!?");
    const auto san = token.substr(0, annotation);
    if (!san.empty()) {
        const bool null_move = san == "Z0" || san == "--";
        if (!null_move && !is_san(san)) {
            throw std::runtime_error("unrecognized SAN: " + std::string(san));
        }
        add_event(game, EventKind::move, 0, std::string(san));
    }
    if (annotation != std::string_view::npos) {
        add_event(game, EventKind::nag, symbolic_nag(token.substr(annotation)));
    }
}

}

PgnReader::PgnReader(std::istream& input, PgnEncoding encoding, std::stop_token stop)
    : input_(input), encoding_(encoding), stop_(stop)
{
    if (peek() == 0xef) {
        require(0xef);
        require(0xbb);
        require(0xbf);
        start_of_line_ = true;
    }
}

int PgnReader::peek()
{
    if (cursor_ == end_ && !eof_) {
        if (stop_.stop_requested()) {
            throw std::runtime_error("import cancelled");
        }
        input_.read(buffer_.data(), static_cast<std::streamsize>(buffer_.size()));
        if (input_.bad() || (input_.fail() && !input_.eof())) {
            throw std::runtime_error("cannot read PGN input");
        }
        cursor_ = 0;
        end_ = static_cast<std::size_t>(input_.gcount());
        bytes_buffered_ += end_;
        eof_ = input_.eof();
    }
    return cursor_ == end_ ? eof : static_cast<unsigned char>(buffer_[cursor_]);
}

int PgnReader::take()
{
    const int c = peek();
    if (c != eof) {
        ++cursor_;
        start_of_line_ = c == '\n' || c == '\r';
        if (++game_bytes_ > max_game_bytes || c == 0) {
            throw std::runtime_error("PGN game exceeds the byte limit or contains a NUL byte");
        }
    }
    return c;
}

void PgnReader::require(int expected)
{
    if (take() != expected) {
        throw std::runtime_error("malformed PGN token; expected '" + std::string(1, static_cast<char>(expected)) + "'");
    }
}

void PgnReader::whitespace()
{
    while (true) {
        const int c = peek();
        if (is_space(c)) {
            take();
        } else if (c == '%' && start_of_line_) {
            while (peek() != eof && peek() != '\n' && peek() != '\r') {
                take();
            }
        } else {
            return;
        }
    }
}

std::string PgnReader::symbol()
{
    std::string value;
    while (!is_delimiter(peek())) {
        if (value.size() == 255) {
            throw std::runtime_error("PGN symbol exceeds 255 bytes");
        }
        value += static_cast<char>(take());
    }
    if (value.empty()) {
        throw std::runtime_error("unexpected PGN delimiter");
    }
    return value;
}

std::string PgnReader::text_until(int delimiter, bool in_tag)
{
    std::string value;
    while (true) {
        const int c = take();
        if (c == delimiter || (delimiter == '\n' && (c == '\r' || c == eof))) {
            return utf8(std::move(value), encoding_);
        }
        if (c == eof || (in_tag && (c == '\r' || c == '\n'))) {
            throw std::runtime_error("unterminated PGN comment or tag value");
        }
        if (in_tag && c == '\\' && (peek() == '"' || peek() == '\\')) {
            value += static_cast<char>(take());
        } else if (c == '\r') {
            if (peek() == '\n') {
                take();
            }
            value += '\n';
        } else {
            value += static_cast<char>(c);
        }
    }
}

Event PgnReader::comment()
{
    if (take() == '{') {
        return {EventKind::comment, 0, text_until('}', false)};
    }
    return {EventKind::line_comment, 0, text_until('\n', false)};
}

void PgnReader::header(Tags& tags)
{
    if (tags.size() == max_game_events) {
        throw std::runtime_error("PGN game exceeds the tag limit");
    }
    require('[');
    whitespace();
    auto name = symbol();
    if (name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) {
        throw std::runtime_error("invalid PGN tag name: " + name);
    }
    whitespace();
    require('"');
    auto value = text_until('"', true);
    whitespace();
    require(']');
    tags.emplace_back(std::move(name), std::move(value));
}

std::optional<Game> PgnReader::next()
{
    game_bytes_ = 0;
    whitespace();
    if (peek() == eof) {
        return std::nullopt;
    }
    Game game;
    game.tags.reserve(12);
    game.events.reserve(96);
    while (peek() == '[' || peek() == '{' || peek() == ';') {
        if (peek() == '[') {
            header(game.tags);
        } else {
            auto event = comment();
            add_event(game, event.kind, 0, std::move(event.text));
        }
        whitespace();
    }

    std::size_t depth = 0;
    while (true) {
        whitespace();
        const int c = peek();
        if (c == eof || c == '[') {
            throw std::runtime_error("missing PGN result marker");
        }
        if (c == '{' || c == ';') {
            auto event = comment();
            add_event(game, event.kind, 0, std::move(event.text));
        } else if (c == '(' || c == ')') {
            take();
            if (c == '(') {
                if (++depth > max_variation_depth) {
                    throw std::runtime_error("PGN variation exceeds the nesting limit");
                }
            } else {
                if (depth == 0) {
                    throw std::runtime_error("unmatched variation end");
                }
                --depth;
            }
            add_event(game, c == '(' ? EventKind::branch : EventKind::end_branch);
        } else if (c == '$') {
            take();
            std::uint32_t nag = 0;
            if (!is_digit(peek())) {
                throw std::runtime_error("missing numeric annotation glyph");
            }
            while (is_digit(peek())) {
                nag = nag * 10 + static_cast<std::uint32_t>(take() - '0');
                if (nag > 65535) {
                    throw std::runtime_error("numeric annotation glyph is out of range");
                }
            }
            add_event(game, EventKind::nag, static_cast<std::uint16_t>(nag));
        } else {
            const auto token = symbol();
            if (const auto result = parse_result(token)) {
                const auto header_result = std::ranges::find(game.tags, "Result", &Tags::value_type::first);
                if (depth != 0 || (header_result != game.tags.end() && header_result->second != token)) {
                    throw std::runtime_error("PGN result inside a variation or inconsistent with the Result tag");
                }
                if (header_result == game.tags.end()) {
                    game.tags.emplace_back("Result", token);
                }
                game.result = *result;
                game.result_index = static_cast<std::uint32_t>(game.events.size());
                break;
            }
            read_san(game, token);
        }
    }
    whitespace();
    while (peek() == '{' || peek() == ';') {
        auto event = comment();
        add_event(game, event.kind, 0, std::move(event.text));
        whitespace();
    }
    return game;
}

void resolve_moves(Game& game)
{
    Replay replay(game.tags);
    for (auto& event : game.events) {
        if (event.kind == EventKind::branch) {
            replay.branch();
        } else if (event.kind == EventKind::end_branch) {
            replay.end_branch();
        } else if (event.kind == EventKind::move) {
            const bool null_move = event.text == "Z0" || event.text == "--";
            const auto move = null_move ? chess::Move(chess::Move::NULL_MOVE) : chess::uci::parseSan(replay.board(), event.text);
            try {
                replay.play(move);
            } catch (const std::runtime_error&) {
                throw std::runtime_error("illegal or unrecognized SAN: " + event.text);
            }
            event.value = encode_move(move);
            event.text.clear();
        }
    }
}

void write_pgn(std::ostream& output, const Game& game)
{
    for (const auto& [name, value] : game.tags) {
        output << '[' << name << " \"";
        for (char c : value) {
            if (c == '"' || c == '\\') {
                output.put('\\');
            }
            output.put(c);
        }
        output << "\"]\n";
    }
    if (tag(game.tags, "Result").empty()) {
        output << "[Result \"" << result_text(game.result) << "\"]\n";
    }
    output.put('\n');

    Replay replay(game.tags);
    for (std::size_t index = 0; index < game.events.size(); ++index) {
        if (index == game.result_index) {
            output << result_text(game.result) << ' ';
        }
        const auto& event = game.events[index];
        switch (event.kind) {
        case EventKind::move: {
            const auto move = replay.decode_move(event.value);
            const auto& board = replay.board();
            const bool null_move = move == chess::Move::NULL_MOVE;
            if (!null_move && !board.isLegal(move)) {
                throw std::runtime_error("illegal move in binary game");
            }
            output << board.fullMoveNumber() << (board.sideToMove() == chess::Color::WHITE ? ". " : "... ")
                   << (null_move ? "Z0" : chess::uci::moveToSan(board, move)) << ' ';
            replay.play(move);
            break;
        }
        case EventKind::comment:
            output << '{' << event.text << "} ";
            break;
        case EventKind::line_comment:
            output << ';' << event.text << '\n';
            break;
        case EventKind::nag:
            output << '$' << event.value << ' ';
            break;
        case EventKind::branch:
            replay.branch();
            output << "( ";
            break;
        case EventKind::end_branch:
            replay.end_branch();
            output << ") ";
            break;
        }
    }
    if (replay.inside_variation()) {
        throw std::runtime_error("unclosed variation in binary game");
    }
    if (game.result_index == game.events.size()) {
        output << result_text(game.result);
    }
    output << "\n\n";
    if (!output) {
        throw std::runtime_error("cannot write PGN output");
    }
}

}
