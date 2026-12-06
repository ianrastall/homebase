#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace chesscore {

struct GameColumn {
    std::string_view tag;
    std::string_view title;
    bool visible;
};

[[nodiscard]] std::span<const GameColumn> game_columns() noexcept;

struct GameSource {
    std::filesystem::path path;
    std::uint64_t games;
};

struct GameOrder {
    // Positions in the input selection (or the full source), grouped by ascending key.
    // Missing values stay at the end in either direction.
    std::vector<std::uint32_t> rows;
    std::vector<std::uint32_t> groups;

    [[nodiscard]] std::uint32_t ordinal(std::size_t position, bool descending) const;
};

struct GameFilter {
    std::string player;
    std::string event;
    std::string year;
};

// Matching ingestion ordinals in source order.
using GameSelection = std::vector<std::uint32_t>;
using SortObserver = std::function<void(std::uint64_t scanned, std::uint64_t total)>;
using GameTablePage = std::vector<std::vector<std::string>>;

[[nodiscard]] std::expected<GameSource, std::string> open_game_source(const std::filesystem::path& directory);

[[nodiscard]] std::expected<GameSelection, std::string> filter_games(std::span<const GameSource> sources,
    const GameFilter& filter, std::stop_token stop = {}, const SortObserver& observer = {});

[[nodiscard]] std::expected<GameOrder, std::string> sort_games(
    std::span<const GameSource> sources, std::size_t column, std::stop_token stop = {}, const SortObserver& observer = {},
    const GameSelection* selection = nullptr);

[[nodiscard]] std::expected<GameTablePage, std::string> game_table_page(
    std::span<const GameSource> sources, std::uint64_t first, std::uint32_t limit,
    const GameOrder* order = nullptr, bool descending = false, std::stop_token stop = {},
    const GameSelection* selection = nullptr);

}
