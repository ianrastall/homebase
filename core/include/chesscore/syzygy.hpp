#pragma once

#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace chesscore {

enum class TablebaseResult { win, cursed_win, draw, blessed_loss, loss, unavailable };
enum class TablebasePosition { moves, unsupported, checkmate, stalemate };

struct TablebaseMove {
    std::string san;
    int from;
    int to;
    char promotion;
    TablebaseResult result;
};

struct TablebaseProbe {
    TablebasePosition position = TablebasePosition::unsupported;
    bool fifty_move_claim = false;
    std::vector<TablebaseMove> moves;
};

[[nodiscard]] TablebaseProbe probe_syzygy(std::string_view fen, bool chess960,
    const std::filesystem::path& directory, std::stop_token stop = {});
void reload_syzygy();

}
