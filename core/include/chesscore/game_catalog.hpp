#pragma once

#include <chesscore/game_table.hpp>

namespace chesscore {

struct DateRange {
    std::uint32_t first = 0;
    std::uint32_t last = 0;
};

struct ColorScore {
    std::uint32_t wins = 0;
    std::uint32_t draws = 0;
    std::uint32_t losses = 0;
    std::uint32_t unfinished = 0;
};

struct PlayerSummary {
    std::string name;
    std::uint32_t games = 0;
    ColorScore white;
    ColorScore black;
    std::uint16_t minimum_elo = 0;
    std::uint16_t maximum_elo = 0;
    DateRange dates;
};

struct TournamentSummary {
    TournamentKey key;
    std::uint32_t games = 0;
    std::size_t rounds = 0;
    DateRange dates;
};

struct GameCatalog {
    std::vector<PlayerSummary> players;
    std::vector<TournamentSummary> tournaments;
};

enum class CatalogSection { players, tournaments };

[[nodiscard]] std::expected<GameCatalog, std::string> build_game_catalog(
    std::span<const GameSource> sources, std::stop_token stop = {}, const SortObserver& observer = {});

[[nodiscard]] std::vector<std::size_t> find_catalog_rows(
    const GameCatalog& catalog, CatalogSection section, std::string_view query, std::stop_token stop = {});

}
