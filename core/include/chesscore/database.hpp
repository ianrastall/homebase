#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <iosfwd>
#include <stop_token>
#include <string>

namespace chesscore {

enum class PgnEncoding { utf8, latin1, mixed_utf8_windows1252 };

[[nodiscard]] std::expected<std::uint64_t, std::string> import_pgn(
    std::istream& input, const std::filesystem::path& destination,
    PgnEncoding encoding = PgnEncoding::utf8, std::stop_token stop = {});

[[nodiscard]] std::expected<std::uint64_t, std::string> export_pgn(
    const std::filesystem::path& database, std::ostream& output, std::stop_token stop = {});

}
