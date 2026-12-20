#pragma once

#include <chesscore/game_table.hpp>

#include "game/game.hpp"

namespace chesscore::detail {

[[nodiscard]] std::string read_game_record(const GameSource& source, std::uint64_t ordinal);
[[nodiscard]] Game decode_game_record(std::string_view body);
[[nodiscard]] std::string encode_game_record(const Game& game);
void replace_game_record(const GameSource& source, std::uint64_t ordinal, std::string_view original,
    std::string_view replacement, std::stop_token stop);

}
