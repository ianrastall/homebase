#pragma once

#include <chesscore/game_table.hpp>

namespace chesscore {

enum class RatedResult : std::uint8_t { white_win, draw, black_win };

struct RatedPlayer {
    std::string name;
    std::uint32_t wins = 0;
    std::uint32_t draws = 0;
    std::uint32_t losses = 0;
};

struct RatedGame {
    std::uint32_t white;
    std::uint32_t black;
    RatedResult result;
};

// Games between players whose results can be compared. Two players are comparable when results lead from each
// to the other: a loss leads to the winner, and a draw leads both ways. Ratings exist only within such a group,
// so a player who won or lost every game is outside it.
struct RatingPool {
    std::vector<RatedPlayer> players; // Games index this list. The tallies cover the games below.
    std::vector<RatedGame> games;
    std::uint64_t unfinished = 0; // Games without a result.
    std::uint64_t unnamed = 0;    // Games that lack a player name or have one name on both sides.
    std::uint64_t other_players = 0;
    std::uint64_t other_games = 0;
};

// Collects the finished games and keeps the group of comparable players with the most games. Every player kept has
// at least the minimum number of games inside the group.
[[nodiscard]] std::expected<RatingPool, std::string> build_rating_pool(std::span<const GameSource> sources,
    const GameSelection* selection = nullptr, std::uint32_t minimum_games = 1, std::stop_token stop = {}, const SortObserver& observer = {});

// Writes the results as PGN without moves. Players are named by their index in the pool.
[[nodiscard]] std::expected<void, std::string> write_rating_games(const RatingPool& pool,
    const std::filesystem::path& destination, std::stop_token stop = {});

}
