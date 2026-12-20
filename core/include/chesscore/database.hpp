#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace chesscore {

enum class PgnEncoding { utf8, latin1, mixed_utf8_windows1252 };

struct ImportProgress {
    std::uint64_t games;
    std::uint64_t bytes;
};

using ImportObserver = std::function<void(ImportProgress)>;

[[nodiscard]] std::expected<std::uint64_t, std::string> import_pgn(
    std::istream& input, const std::filesystem::path& destination,
    PgnEncoding encoding = PgnEncoding::utf8, std::stop_token stop = {}, const ImportObserver& observer = {});

[[nodiscard]] std::expected<std::uint64_t, std::string> export_pgn(
    const std::filesystem::path& database, std::ostream& output, std::stop_token stop = {});

struct GameHeaders {
    std::string white;
    std::string black;
    std::string result;
    std::string event;
    std::string date;
};

[[nodiscard]] std::expected<std::vector<GameHeaders>, std::string> game_headers(
    const std::filesystem::path& database, std::uint64_t first, std::uint32_t limit);

[[nodiscard]] std::expected<std::uint64_t, std::string> save_databases(
    std::span<const std::filesystem::path> sources, const std::filesystem::path& destination, std::stop_token stop = {});

// Flush the file to the disk when the sources are going to be deleted. It takes as long as the disk needs to write it.
[[nodiscard]] std::expected<std::uint64_t, std::string> export_databases(
    std::span<const std::filesystem::path> sources, const std::filesystem::path& destination, std::stop_token stop = {}, bool flush = false);

}
