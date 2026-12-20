#pragma once

#include <chesscore/game_table.hpp>

#include <optional>

namespace chesscore {

struct DatabaseProblem {
    std::optional<std::uint64_t> game; // Its number in the database, from 0.
    std::string message;
};

struct DatabaseCheck {
    std::uint64_t games = 0;
    std::uint64_t edited = 0;        // Games that were saved from the Board since the last compaction.
    std::uint64_t damaged_games = 0; // Games without a readable record.
    std::uint64_t problem_count = 0;
    std::vector<DatabaseProblem> problems; // The first maximum_problems.
    bool compared = false;      // The files were compared with their checksums.
    bool recorded = false;      // Checksums were missing and have been added for the next check.
    bool index_removed = false; // The saved position index was wrong. The Opening Tree builds it again.
};

inline constexpr std::size_t maximum_problems = 1000;

// Reads every game, replays its moves and compares the files with their checksums.
[[nodiscard]] std::expected<DatabaseCheck, std::string> check_database(
    const std::filesystem::path& directory, std::stop_token stop = {}, const SortObserver& observer = {});

struct Compaction {
    std::uint64_t games = 0;
    std::uint64_t merged = 0; // Edited games that were stored separately. Nothing was written when there were none.
    std::uint64_t bytes_before = 0;
    std::uint64_t bytes_after = 0;
};

// Writes the edited games into the main files. The database is built again beside the folder and then replaces it,
// so an interruption leaves the old or the new one. Games keep their numbers.
[[nodiscard]] std::expected<Compaction, std::string> compact_database(
    const std::filesystem::path& directory, std::stop_token stop = {}, const SortObserver& observer = {});

struct Salvage {
    std::uint64_t games = 0;    // Copied.
    std::uint64_t skipped = 0;  // Not readable.
    std::uint64_t restored = 0; // Copied from before an edit, because the edited record was not readable.
    std::vector<DatabaseProblem> problems;
};

// Copies every readable game of a damaged database to a new one.
[[nodiscard]] std::expected<Salvage, std::string> salvage_database(const std::filesystem::path& directory,
    const std::filesystem::path& destination, std::stop_token stop = {}, const SortObserver& observer = {});

}
