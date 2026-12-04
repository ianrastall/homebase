#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace chesscore {

struct BookMove {
    std::string san;
    std::string next_fen;
    std::uint16_t weight;
    std::uint32_t learn;
};

struct BookPosition {
    std::string fen;
    std::uint64_t entries;
    std::vector<BookMove> moves;
};

[[nodiscard]] std::expected<BookPosition, std::string> polyglot_moves(
    const std::filesystem::path& book, std::string_view fen);

[[nodiscard]] std::expected<std::uint64_t, std::string> export_polyglot_survey(
    const std::filesystem::path& book, std::string_view fen, const std::filesystem::path& output,
    unsigned max_plies, std::stop_token stop = {});

}
