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

// Position signatures that let a search skip most games. They describe the base records, which never
// change, and are saved in each database folder as positions.idx. Searches always replay edited games.
class PositionIndex {
public:
    // Smaller sources are quick to replay and get no index.
    static constexpr std::uint64_t min_source_games = 16'384;

    // Opens the saved index of each source and builds the missing ones. An index that cannot be
    // saved stays in memory, within a limit. Sources past that limit are searched without one.
    [[nodiscard]] static std::expected<std::shared_ptr<const PositionIndex>, std::string> build(
        std::span<const GameSource> sources, std::stop_token stop = {}, const SortObserver& observer = {},
        std::uint64_t min_games = min_source_games);

    // Uses the saved indexes only.
    [[nodiscard]] static std::shared_ptr<const PositionIndex> open(std::span<const GameSource> sources);

    [[nodiscard]] bool covers(std::span<const GameSource> sources) const;
    // Whether every source has its index on disk.
    [[nodiscard]] bool saved() const;

    class Reader;

private:
    using Signature = std::array<std::uint64_t, 8>;

    struct Part {
        GameSource source;
        bool saved = false;
        std::vector<Signature> signatures;
    };

    std::vector<Part> parts_;
};

// First main-line occurrence per game, including starting and final positions.
// The index is optional. Every candidate is checked against the actual position.
[[nodiscard]] std::expected<OpeningTree, std::string> search_position(std::span<const GameSource> sources,
    const PositionQuery& query, const PositionIndex* index = nullptr,
    std::stop_token stop = {}, const SortObserver& observer = {});

}
