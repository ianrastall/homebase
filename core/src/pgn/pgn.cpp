#include "pgn.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <istream>
#include <stdexcept>

namespace chesscore::detail {
namespace {

constexpr int eof = std::char_traits<char>::eof();

// The tokenizer classifies every input byte, so a table replaces chains of comparisons.
enum CharClass : std::uint8_t { space_class = 1, delimiter_class = 2, digit_class = 4, tag_name_class = 8, nul_class = 16 };

constexpr auto char_classes = [] {
    std::array<std::uint8_t, 256> table{};
    for (const unsigned char c : std::string_view(" \t\n\v\f\r")) {
        table[c] = space_class | delimiter_class;
    }
    for (const unsigned char c : std::string_view("[]{}();$\"%")) {
        table[c] = delimiter_class;
    }
    for (unsigned c = '0'; c <= '9'; ++c) {
        table[c] = digit_class | tag_name_class;
    }
    for (unsigned c = 'A'; c <= 'Z'; ++c) {
        table[c] = tag_name_class;
        table[c + ('a' - 'A')] = tag_name_class;
    }
    table['_'] = tag_name_class;
    table[0] = nul_class;
    return table;
}();

bool has_class(unsigned char c, std::uint8_t classes) noexcept
{
    return (char_classes[c] & classes) != 0;
}

bool is_space(int c) noexcept
{
    return c != eof && has_class(static_cast<unsigned char>(c), space_class);
}

bool is_digit(int c) noexcept
{
    return c != eof && has_class(static_cast<unsigned char>(c), digit_class);
}

bool is_delimiter(int c) noexcept
{
    return c == eof || has_class(static_cast<unsigned char>(c), delimiter_class);
}

bool is_piece_letter(char c) noexcept
{
    return c == 'N' || c == 'B' || c == 'R' || c == 'Q';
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
    if (!text.empty() && is_piece_letter(text.back())) {
        text.remove_suffix(1);
        if (text.ends_with('=')) {
            text.remove_suffix(1);
        }
    }
    if (text.size() < 2 || !is_square(text.substr(text.size() - 2))) {
        return false;
    }
    text.remove_suffix(2);
    if (!text.empty() && (is_piece_letter(text.front()) || text.front() == 'K')) {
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

constexpr std::array<unsigned, 32> extensions{
    0x20ac, 0x81, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
    0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8d, 0x017d, 0x8f,
    0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x9d, 0x017e, 0x0178
};

void append_legacy_byte(std::string& output, unsigned value, bool windows1252)
{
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
    if (text == "*") return Result::unfinished;
    if (text == "1-0") return Result::white_win;
    if (text == "0-1") return Result::black_win;
    if (text == "1/2-1/2") return Result::draw;
    return std::nullopt;
}

constexpr std::size_t max_symbol_bytes = 255;

void check_symbol_size(std::size_t length)
{
    if (length > max_symbol_bytes) {
        throw std::runtime_error("PGN symbol exceeds 255 bytes");
    }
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

Event& add_event(Game& game, EventKind kind, std::uint16_t value = 0)
{
    if (game.events.size() == max_game_events) {
        throw std::runtime_error("game exceeds the event limit");
    }
    return game.events.emplace_back(kind, value);
}

void read_san(Game& game, std::string_view token, std::uint32_t end)
{
    // Tokens are short, so plain loops beat the vectorized library searches here.
    std::size_t start = 0;
    while (start < token.size() && is_digit(static_cast<unsigned char>(token[start]))) {
        ++start;
    }
    if (start == token.size() || token[start] != '.') {
        start = 0;
    }
    while (start < token.size() && token[start] == '.') {
        ++start;
    }
    if (start == token.size()) {
        return;
    }
    token.remove_prefix(start);
    std::size_t annotation = 0;
    while (annotation < token.size() && token[annotation] != '!' && token[annotation] != '?') {
        ++annotation;
    }
    const auto san = token.substr(0, annotation);
    if (!san.empty()) {
        const bool null_move = san == "Z0" || san == "--";
        if (!null_move && !is_san(san)) {
            throw std::runtime_error("unrecognized SAN: " + std::string(san));
        }
        auto& event = add_event(game, EventKind::move);
        event.text.assign(san);
        event.end = end - static_cast<std::uint32_t>(token.size() - annotation);
    }
    if (annotation != token.size()) {
        add_event(game, EventKind::nag, symbolic_nag(token.substr(annotation))).end = end;
    }
}

}

std::string decode_text(std::string text, PgnEncoding encoding) { return utf8(std::move(text), encoding); }
std::size_t utf8_sequence(std::string_view text) noexcept { return utf8_width(text); }
const std::array<unsigned, 32>& windows1252_extensions() noexcept { return extensions; }

PgnReader::PgnReader(std::string_view text, PgnEncoding encoding, bool start_of_input, bool start_of_line)
    : text_(text), encoding_(encoding), start_of_line_(start_of_line)
{
    if (start_of_input && peek() == 0xef) {
        require(0xef);
        require(0xbb);
        require(0xbf);
        start_of_line_ = true;
    }
}

void PgnReader::count_game_bytes(std::size_t length)
{
    if (length > max_game_bytes - game_bytes_) {
        throw std::runtime_error("PGN game exceeds the byte limit");
    }
    game_bytes_ += length;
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
    while (cursor_ < text_.size()) {
        const auto begin = cursor_;
        while (cursor_ < text_.size() && has_class(static_cast<unsigned char>(text_[cursor_]), space_class)) {
            ++cursor_;
        }
        if (cursor_ != begin) {
            count_game_bytes(cursor_ - begin);
            const char last = text_[cursor_ - 1];
            start_of_line_ = last == '\n' || last == '\r';
            continue;
        }
        if (text_[cursor_] != '%' || !start_of_line_) {
            return;
        }
        while (peek() != eof && peek() != '\n' && peek() != '\r') {
            take();
        }
    }
}

std::string_view PgnReader::take_text(std::size_t begin)
{
    count_game_bytes(cursor_ - begin);
    start_of_line_ = false;
    return text_.substr(begin, cursor_ - begin);
}

std::string_view PgnReader::symbol()
{
    if (is_delimiter(peek())) {
        throw std::runtime_error("unexpected PGN delimiter");
    }
    const auto begin = cursor_;
    while (cursor_ < text_.size() && !has_class(static_cast<unsigned char>(text_[cursor_]), delimiter_class | nul_class)) {
        ++cursor_;
    }
    if (cursor_ < text_.size() && text_[cursor_] == 0) {
        throw std::runtime_error("PGN game contains a NUL byte");
    }
    check_symbol_size(cursor_ - begin);
    return take_text(begin);
}

std::string PgnReader::text_until(int delimiter, bool in_tag)
{
    std::string value;
    // Bytes outside the copy loop are ASCII, so text without a high byte needs no conversion.
    unsigned char high_bits = 0;
    while (true) {
        const auto begin = cursor_;
        while (cursor_ < text_.size()) {
            const auto raw = static_cast<unsigned char>(text_[cursor_]);
            if (raw == delimiter || raw == 0 || raw == '\r' || raw == '\n' || (in_tag && raw == '\\')) break;
            high_bits |= raw;
            ++cursor_;
        }
        if (cursor_ != begin) {
            value.append(take_text(begin));
        }
        const int c = take();
        if (c == delimiter || (delimiter == '\n' && (c == '\r' || c == eof))) {
            return (high_bits & 0x80) != 0 ? utf8(std::move(value), encoding_) : value;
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

void PgnReader::comment(Game& game)
{
    const bool block = take() == '{';
    auto text = text_until(block ? '}' : '\n', false);
    auto& event = add_event(game, block ? EventKind::comment : EventKind::line_comment);
    event.text = std::move(text);
    event.end = static_cast<std::uint32_t>(cursor_);
}

void PgnReader::header(Tags& tags)
{
    if (tags.size() == max_game_events) {
        throw std::runtime_error("PGN game exceeds the tag limit");
    }
    require('[');
    whitespace();
    std::string name(symbol());
    if (!std::ranges::all_of(name, [](unsigned char c) { return has_class(c, tag_name_class); })) {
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
    Game game;
    if (!read(game)) return std::nullopt;
    return game;
}

bool PgnReader::read(Game& game)
{
    game_bytes_ = 0;
    whitespace();
    if (peek() == eof) {
        return false;
    }
    game.tags.reserve(24);
    game.events.reserve(128);
    while (peek() == '[' || peek() == '{' || peek() == ';') {
        if (peek() == '[') {
            header(game.tags);
        } else {
            comment(game);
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
            comment(game);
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
            add_event(game, c == '(' ? EventKind::branch : EventKind::end_branch).end = static_cast<std::uint32_t>(cursor_);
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
            add_event(game, EventKind::nag, static_cast<std::uint16_t>(nag)).end = static_cast<std::uint32_t>(cursor_);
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
                game.result_end = static_cast<std::uint32_t>(cursor_);
                break;
            }
            read_san(game, token, static_cast<std::uint32_t>(cursor_));
        }
    }
    whitespace();
    while (peek() == '{' || peek() == ';') {
        comment(game);
        whitespace();
    }
    return true;
}

std::size_t GameStarts::next(std::string_view text, std::size_t from)
{
    constexpr auto none = std::string_view::npos;
    // Work on locals: the byte loads may alias the members, which would force a reload on every byte.
    const auto* const data = reinterpret_cast<const unsigned char*>(text.data());
    const auto size = text.size();
    auto i = from;
    auto state = state_;
    auto word = word_;
    auto depth = depth_;
    auto line_start = line_start_;
    auto game_over = game_over_;
    const auto start_game = [&](std::size_t position) {
        word_ = none;
        depth_ = 0;
        state_ = State::normal;
        line_start_ = line_start;
        game_over_ = false;
        return position;
    };

    while (i < size) {
        switch (state) {
        case State::brace_comment: {
            const auto* close = static_cast<const unsigned char*>(std::memchr(data + i, '}', size - i));
            if (close == nullptr) {
                i = size;
            } else {
                i = static_cast<std::size_t>(close - data) + 1;
                state = State::normal;
                line_start = false;
            }
            continue;
        }
        case State::line_comment:
            while (i < size && data[i] != '\n' && data[i] != '\r') {
                ++i;
            }
            if (i < size) {
                state = State::normal; // Scan the line break as ordinary text.
            }
            continue;
        case State::tag_value:
            while (i < size && data[i] != '"' && data[i] != '\\' && data[i] != '\n' && data[i] != '\r') {
                ++i;
            }
            if (i == size) {
                continue;
            }
            if (data[i] == '"') {
                state = State::normal;
                line_start = false;
                ++i;
            } else if (data[i] == '\\') {
                state = State::tag_escape;
                ++i;
            } else {
                state = State::normal; // PgnReader rejects this value. Scan the break as ordinary text.
            }
            continue;
        case State::tag_escape:
            state = State::tag_value;
            if (data[i] == '"' || data[i] == '\\') {
                ++i;
            }
            continue;
        case State::nag:
            // PgnReader reads a NAG's digits as one token and starts the next token right after them.
            while (i < size && has_class(data[i], digit_class)) {
                ++i;
            }
            if (i < size) {
                state = State::normal;
            }
            continue;
        case State::normal:
            break;
        }

        while (i < size && state == State::normal) {
            const auto c = data[i];
            const auto classes = char_classes[c];
            if ((classes & delimiter_class) == 0) {
                if (word == none) {
                    if (game_over) {
                        return start_game(i);
                    }
                    word = i;
                }
                do {
                    ++i;
                } while (i < size && (char_classes[data[i]] & delimiter_class) == 0);
                line_start = false;
                continue;
            }
            if (word != none) {
                if (depth == 0 && parse_result(text.substr(word, i - word))) {
                    game_over = true;
                }
                word = none;
            }
            if ((classes & space_class) != 0) {
                do {
                    ++i;
                } while (i < size && has_class(data[i], space_class));
                line_start = data[i - 1] == '\n' || data[i - 1] == '\r';
                continue;
            }
            ++i;
            if (c == '{') {
                state = State::brace_comment;
                continue;
            }
            if (c == ';' || (c == '%' && line_start)) {
                state = State::line_comment;
                continue;
            }
            if (game_over) {
                return start_game(i - 1);
            }
            if (c == '(') {
                ++depth;
            } else if (c == ')') {
                if (depth != 0) {
                    --depth;
                }
            } else if (c == '"') {
                state = State::tag_value;
            } else if (c == '$') {
                state = State::nag;
            }
            line_start = false;
        }
    }
    state_ = state;
    word_ = word;
    depth_ = depth;
    line_start_ = line_start;
    game_over_ = game_over;
    return none;
}

PgnChunker::PgnChunker(std::istream& input, std::stop_token stop, std::size_t batch_games, std::size_t batch_bytes)
    : input_(input), stop_(stop), batch_games_(batch_games), batch_bytes_(batch_bytes), pending_(buffer())
{
}

std::optional<PgnChunker::Chunk> PgnChunker::next()
{
    while (!done_) {
        while (scanned_ < pending_.size()) {
            const auto start = starts_.next(pending_, scanned_);
            if (start == std::string::npos) {
                scanned_ = pending_.size();
                break;
            }
            scanned_ = start;
            if (games_ >= batch_games_ || start >= batch_bytes_) {
                return cut(start);
            }
            ++games_;
            game_start_ = start;
        }
        if (pending_.size() - game_start_ > max_game_bytes) {
            // This game is over the limit. Hand it over so that its reader reports the error, and stop reading.
            done_ = true;
            auto chunk = cut(pending_.size());
            chunk.truncated = true;
            return chunk;
        }
        if (!read()) {
            done_ = true;
            if (!pending_.empty()) {
                return cut(pending_.size());
            }
        }
    }
    return std::nullopt;
}

PgnChunker::Chunk PgnChunker::cut(std::size_t end)
{
    Chunk chunk;
    chunk.start_of_input = start_of_input_;
    chunk.start_of_line = start_of_line_;
    chunk.text = std::move(pending_);
    pending_ = buffer();
    pending_.assign(chunk.text, end);
    chunk.text.resize(end);
    offset_ += end;
    chunk.end_offset = offset_;
    start_of_input_ = false;
    start_of_line_ = starts_.at_line_start();
    scanned_ -= end;
    games_ = 1;
    game_start_ = 0;
    return chunk;
}

void PgnChunker::recycle(std::string buffer)
{
    buffer.clear();
    spare_.push_back(std::move(buffer));
}

std::string PgnChunker::buffer()
{
    if (spare_.empty()) {
        std::string fresh;
        fresh.reserve(batch_bytes_ + 256 * 1024);
        return fresh;
    }
    auto reused = std::move(spare_.back());
    spare_.pop_back();
    return reused;
}

bool PgnChunker::read()
{
    if (stop_.stop_requested()) {
        throw std::runtime_error("import cancelled");
    }
    if (input_ended_) {
        return false;
    }
    if (!next_block_.valid()) {
        prefetch();
    }
    block_ = next_block_.get();
    if (block_.empty()) {
        input_ended_ = true;
        return false;
    }
    pending_.append(block_);
    prefetch();
    return true;
}

void PgnChunker::prefetch()
{
    // Only one read is in flight at a time, so the stream is never used concurrently.
    next_block_ = std::async(std::launch::async, [this, block = std::move(block_)]() mutable {
        constexpr std::size_t size = 1024 * 1024;
        block.resize(size);
        input_.read(block.data(), static_cast<std::streamsize>(size));
        if (input_.bad() || (input_.fail() && !input_.eof())) {
            throw std::runtime_error("cannot read PGN input");
        }
        block.resize(static_cast<std::size_t>(input_.gcount()));
        return block;
    });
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
            try {
                event.value = encode_move(replay.play_san(event.text));
            } catch (const std::runtime_error&) {
                throw std::runtime_error("illegal or unrecognized SAN: " + event.text);
            }
            event.text.clear();
        }
    }
}

void write_pgn(std::string& output, const Game& game)
{
    const auto append_number = [&output](std::uint32_t value) {
        std::array<char, 10> digits;
        const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), value).ptr;
        output.append(digits.data(), end);
    };
    for (const auto& [name, value] : game.tags) {
        output += '[';
        output += name;
        output += " \"";
        for (const char c : value) {
            if (c == '"' || c == '\\') {
                output += '\\';
            }
            output += c;
        }
        output += "\"]\n";
    }
    if (tag(game.tags, "Result").empty()) {
        output += "[Result \"";
        output += result_text(game.result);
        output += "\"]\n";
    }
    output += '\n';

    Replay replay(game.tags);
    for (std::size_t index = 0; index < game.events.size(); ++index) {
        if (index == game.result_index) {
            output += result_text(game.result);
            output += ' ';
        }
        const auto& event = game.events[index];
        switch (event.kind) {
        case EventKind::move: {
            const auto move = replay.decode_move(event.value);
            if (!replay.legal(move)) {
                throw std::runtime_error("illegal move in binary game");
            }
            const auto& board = replay.board();
            append_number(board.fullMoveNumber());
            output += board.sideToMove() == chess::Color::WHITE ? ". " : "... ";
            output += move == chess::Move::NULL_MOVE ? "Z0" : chess::uci::moveToSan(board, move);
            output += ' ';
            replay.apply(move);
            break;
        }
        case EventKind::comment:
            output += '{';
            output += event.text;
            output += "} ";
            break;
        case EventKind::line_comment:
            output += ';';
            output += event.text;
            output += '\n';
            break;
        case EventKind::nag:
            output += '$';
            append_number(event.value);
            output += ' ';
            break;
        case EventKind::branch:
            replay.branch();
            output += "( ";
            break;
        case EventKind::end_branch:
            replay.end_branch();
            output += ") ";
            break;
        }
    }
    if (replay.inside_variation()) {
        throw std::runtime_error("unclosed variation in binary game");
    }
    if (game.result_index == game.events.size()) {
        output += result_text(game.result);
    }
    output += "\n\n";
}

}
