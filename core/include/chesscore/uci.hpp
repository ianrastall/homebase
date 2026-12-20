#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace chesscore {

struct EngineScore {
    int value;
    bool mate = false;
    bool winning_mate_zero = false;
};

struct UciInfo {
    int depth;
    int multipv;
    EngineScore score;
    std::uint64_t nodes_per_second;
    bool bounded;
    std::string_view pv; // View into the input line.
};

[[nodiscard]] std::optional<UciInfo> parse_uci_info(std::string_view line);
[[nodiscard]] EngineScore white_score(EngineScore score, bool white_to_move);
[[nodiscard]] std::string evaluation_text(EngineScore score);
[[nodiscard]] std::optional<EngineScore> read_evaluation(std::string_view comment);
[[nodiscard]] int white_evaluation_share(EngineScore score);
[[nodiscard]] int move_quality_nag(EngineScore best, EngineScore played);
[[nodiscard]] std::string format_uci_pv(std::string_view fen, bool chess960, std::string_view pv);

}
