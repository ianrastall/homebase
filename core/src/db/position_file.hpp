#pragma once

#include <chesscore/game_table.hpp>

#include <array>
#include <cstdint>
#include <filesystem>

// positions.idx holds one signature of the main-line positions of each base record.
namespace chesscore::detail {

// Three bits in a 512-bit signature exclude most unrelated games. Collisions
// cost a replay, never a false match.
using Signature = std::array<std::uint64_t, 8>;

inline constexpr std::size_t position_header_size = 32;

inline void mark_position(Signature& bits, std::uint64_t key)
{
    for (int i = 0; i < 3; ++i, key >>= 9) bits[(key >> 6) & 7] |= std::uint64_t{1} << (key & 63);
}

[[nodiscard]] std::filesystem::path position_file(const GameSource& source);
// Whether the file exists and belongs to these games.
[[nodiscard]] bool has_saved_positions(const GameSource& source);

}
