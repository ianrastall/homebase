#pragma once

#include <chesscore/database.hpp>
#include <chesscore/game_table.hpp>

namespace chesscore {

struct NameNormalization {
    std::uint64_t games = 0;
    std::uint64_t replacements = 0;
};

[[nodiscard]] std::expected<std::size_t, std::string> pack_player_names(
    const std::filesystem::path& text, const std::filesystem::path& destination, std::stop_token stop = {});

[[nodiscard]] std::expected<std::size_t, std::string> export_player_names(
    std::span<const GameSource> sources, const std::filesystem::path& destination, std::stop_token stop = {},
    const SortObserver& observer = {});

[[nodiscard]] std::expected<NameNormalization, std::string> normalize_player_names(
    std::span<const GameSource> sources, const std::filesystem::path& names, const std::filesystem::path& destination,
    std::stop_token stop = {}, const ImportObserver& observer = {});

}
