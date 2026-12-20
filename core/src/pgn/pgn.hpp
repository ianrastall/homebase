#pragma once

#include <chesscore/database.hpp>

#include "game/game.hpp"

#include <array>
#include <future>
#include <optional>

namespace chesscore::detail {

// Parses games from PGN text that is already in memory.
class PgnReader {
public:
    // start_of_input allows a UTF-8 byte order mark. start_of_line says whether the text follows a line break.
    PgnReader(std::string_view text, PgnEncoding encoding, bool start_of_input = true, bool start_of_line = true);
    [[nodiscard]] std::optional<Game> next();
    // Reads the next game into an empty game and returns false at the end. After an error the game holds what came before it.
    [[nodiscard]] bool read(Game& game);
    [[nodiscard]] std::size_t offset() const noexcept { return cursor_; }

private:
    [[nodiscard]] int peek() const noexcept
    {
        return cursor_ == text_.size() ? std::char_traits<char>::eof() : static_cast<unsigned char>(text_[cursor_]);
    }
    int take();
    void count_game_bytes(std::size_t length);
    void require(int expected);
    void whitespace();
    [[nodiscard]] std::string_view take_text(std::size_t begin);
    [[nodiscard]] std::string_view symbol();
    [[nodiscard]] std::string text_until(int delimiter, bool in_tag);
    void comment(Game& game);
    void header(Tags& tags);

    std::string_view text_;
    PgnEncoding encoding_;
    std::size_t cursor_ = 0;
    std::size_t game_bytes_ = 0;
    bool start_of_line_;
};

// Finds where games begin in raw PGN without tokenizing it fully. A game begins at the first significant byte after a
// result token at variation depth zero, so comments after a result stay with that game, as in PgnReader.
// For text that PgnReader accepts, each reported position is where PgnReader begins a game. Past the first game
// that PgnReader rejects, reports may be wrong, but that game is still read from a true start and fails first.
class GameStarts {
public:
    // Scans text from `from` and returns the next game start, or npos once the text is exhausted. The scanner keeps
    // its state between calls, so later calls must pass the same text, extended, and continue from the returned position.
    [[nodiscard]] std::size_t next(std::string_view text, std::size_t from);
    // Whether the byte before the last reported start ended a line.
    [[nodiscard]] bool at_line_start() const noexcept { return line_start_; }

private:
    enum class State : std::uint8_t { normal, brace_comment, line_comment, tag_value, tag_escape, nag };

    std::size_t word_ = std::string_view::npos;
    std::size_t depth_ = 0;
    State state_ = State::normal;
    bool line_start_ = true;
    bool game_over_ = false;
};

// Reads PGN from a stream and cuts it into chunks of whole games that PgnReader can parse independently.
class PgnChunker {
public:
    struct Chunk {
        std::string text;
        std::uint64_t end_offset = 0;
        bool start_of_input = false;
        bool start_of_line = true;
        // The chunk ends inside a game that already exceeds the byte limit, so reading stopped.
        bool truncated = false;
    };

    PgnChunker(std::istream& input, std::stop_token stop, std::size_t batch_games, std::size_t batch_bytes);
    PgnChunker(const PgnChunker&) = delete;
    PgnChunker& operator=(const PgnChunker&) = delete;
    [[nodiscard]] std::optional<Chunk> next();
    // Returns a parsed chunk's text buffer for reuse, which avoids faulting in fresh pages for every chunk.
    void recycle(std::string buffer);

private:
    [[nodiscard]] Chunk cut(std::size_t end);
    [[nodiscard]] std::string buffer();
    bool read();
    void prefetch();

    std::istream& input_;
    std::stop_token stop_;
    std::size_t batch_games_;
    std::size_t batch_bytes_;
    GameStarts starts_;
    std::vector<std::string> spare_;
    std::string pending_;
    std::size_t scanned_ = 0;
    std::size_t games_ = 1;
    std::size_t game_start_ = 0;
    std::uint64_t offset_ = 0;
    bool start_of_input_ = true;
    bool start_of_line_ = true;
    bool done_ = false;
    bool input_ended_ = false;
    std::string block_;
    // Reads the next block while the current one is scanned. Declared last so it finishes first on destruction.
    std::future<std::string> next_block_;
};

// Converts text to UTF-8. Throws when the encoding is UTF-8 and the text is not.
[[nodiscard]] std::string decode_text(std::string text, PgnEncoding encoding);
// Bytes in the UTF-8 sequence that starts the text, or 0 when it is not valid.
[[nodiscard]] std::size_t utf8_sequence(std::string_view text) noexcept;
// The code points of Windows-1252 bytes 0x80 to 0x9f.
[[nodiscard]] const std::array<unsigned, 32>& windows1252_extensions() noexcept;

// Appends one game in normalized PGN form.
void write_pgn(std::string& output, const Game& game);
void resolve_moves(Game& game);

}
