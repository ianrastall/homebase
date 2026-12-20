#pragma once

#include <chesscore/game_table.hpp>

#include <array>
#include <memory>

namespace chesscore {

struct OpeningMove {
    std::string san;
    std::string uci;
    std::uint32_t white = 0;
    std::uint32_t draws = 0;
    std::uint32_t black = 0;
    std::uint32_t unfinished = 0;

    [[nodiscard]] std::uint32_t games() const noexcept { return white + draws + black + unfinished; }
};

struct OpeningTree {
    GameSelection matches;
    std::vector<OpeningMove> moves;
    std::uint32_t ended = 0;
};

// A session snapshot. Invalidate it after any source change, including saved edits.
class PositionIndex {
public:
    [[nodiscard]] static std::expected<std::shared_ptr<const PositionIndex>, std::string> build(
        std::span<const GameSource> sources, std::stop_token stop = {}, const SortObserver& observer = {});

    [[nodiscard]] bool candidate(std::size_t row, std::uint64_t key) const;
    [[nodiscard]] bool covers(std::span<const GameSource> sources) const;

private:
    std::vector<GameSource> sources_;
    std::vector<std::array<std::uint64_t, 8>> signatures_;
};

// First main-line occurrence per game, including starting and final positions.
// The index is optional. Every candidate is checked against the actual position.
[[nodiscard]] std::expected<OpeningTree, std::string> search_position(std::span<const GameSource> sources,
    const PositionQuery& query, const PositionIndex* index = nullptr,
    std::stop_token stop = {}, const SortObserver& observer = {});

}
