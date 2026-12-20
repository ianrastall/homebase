#pragma once

#include <chesscore/database.hpp>
#include <chesscore/game_table.hpp>

#include <array>

namespace chesscore {

struct PreviewPosition {
    // Squares run from a1 to h8. Uppercase letters are White, lowercase Black, and '.' is empty.
    std::array<char, 64> pieces;
    std::string fen;
    bool white_to_move = true;
    std::string san;
    std::uint32_t move_number = 0;
    int from = -1;
    int to = -1;
    std::string uci;
};

struct GamePreview {
    GameHeaders headers;
    std::vector<PreviewPosition> positions;
    bool truncated = false;
    bool chess960 = false;
};

inline constexpr std::size_t preview_plies = 1024;

[[nodiscard]] std::expected<GamePreview, std::string> read_game_preview(
    const GameSource& source, std::uint64_t game, std::stop_token stop = {});

enum class BoardMoveError { illegal, promotion_required };

[[nodiscard]] std::expected<PreviewPosition, BoardMoveError> play_board_move(
    std::string_view fen, bool chess960, int from, int to, char promotion = '\0');

}
