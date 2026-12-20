#pragma once

#include <chesscore/game_table.hpp>

namespace chesscore {

struct CrosstablePlayer {
    std::string name;
    std::uint16_t elo = 0;         // The first rating recorded in the games.
    std::uint32_t games = 0;       // Finished games.
    std::uint32_t half_points = 0;
    double tiebreak = 0;           // Sonneborn-Berger for a round robin, otherwise Buchholz.
    int performance = 0;           // Zero when no finished game has a rated opponent.
};

struct CrosstableGame {
    std::uint32_t white; // Index of the player in final order.
    std::uint32_t black;
    std::uint32_t ordinal; // Ingestion ordinal across the sources.
    std::uint32_t round;   // Zero when the game has no numbered round.
    std::uint8_t white_half_points;
    bool finished;
};

struct Crosstable {
    // Ordered by points, the tie-break, the number of wins and the name.
    std::vector<CrosstablePlayer> players;
    // Ordered by round and date. Games without a round come last.
    std::vector<CrosstableGame> games;
    bool round_robin = false; // At least 60 percent of the pairs met.
    bool too_many_players = false; // The lists are empty.
    std::uint64_t unnamed = 0; // Games that lack a player name or have one name on both sides.
};

[[nodiscard]] std::expected<Crosstable, std::string> build_crosstable(std::span<const GameSource> sources,
    const GameSelection* selection = nullptr, std::size_t maximum_players = 2000, std::stop_token stop = {},
    const SortObserver& observer = {});

}
