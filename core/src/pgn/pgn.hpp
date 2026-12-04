#pragma once

#include <chesscore/database.hpp>

#include "game/game.hpp"

#include <array>
#include <optional>

namespace chesscore::detail {

class PgnReader {
public:
    PgnReader(std::istream& input, PgnEncoding encoding, std::stop_token stop);
    [[nodiscard]] std::optional<Game> next();
    [[nodiscard]] std::uint64_t bytes_read() const noexcept { return bytes_buffered_ - end_ + cursor_; }

private:
    [[nodiscard]] int peek();
    int take();
    void require(int expected);
    void whitespace();
    [[nodiscard]] std::string symbol();
    [[nodiscard]] std::string text_until(int delimiter, bool in_tag);
    [[nodiscard]] Event comment();
    void header(Tags& tags);

    std::istream& input_;
    PgnEncoding encoding_;
    std::stop_token stop_;
    std::array<char, 64 * 1024> buffer_;
    std::size_t cursor_ = 0;
    std::size_t end_ = 0;
    std::size_t game_bytes_ = 0;
    std::uint64_t bytes_buffered_ = 0;
    bool start_of_line_ = true;
    bool eof_ = false;
};

void write_pgn(std::ostream& output, const Game& game);
void resolve_moves(Game& game);

}
