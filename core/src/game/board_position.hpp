#pragma once

#include <chesscore/game_preview.hpp>

#include "game.hpp"

namespace chesscore::detail {

[[nodiscard]] PreviewPosition preview_position(const chess::Board& board);
[[nodiscard]] PreviewPosition advance_preview(Replay& replay, chess::Move move);

struct EncodedBoardMove {
    std::uint16_t code;
    PreviewPosition position;
};

[[nodiscard]] std::expected<EncodedBoardMove, BoardMoveError> board_move(
    std::string_view fen, bool chess960, int from, int to, char promotion);

}
