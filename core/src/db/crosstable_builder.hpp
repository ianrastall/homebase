#pragma once

#include <chesscore/crosstable.hpp>

#include "game/game_columns.hpp"

#include <unordered_map>

namespace chesscore::detail {

struct TooManyPlayers {};

// Throws TooManyPlayers as soon as the limit is passed, so a whole database does not need a full scan.
class CrosstableBuilder {
public:
    explicit CrosstableBuilder(std::size_t maximum_players) : maximum_(maximum_players) {}

    void add(const CatalogHeaders& game, std::uint32_t ordinal);
    void merge(CrosstableBuilder other);
    [[nodiscard]] Crosstable finish();

private:
    struct TextHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view text) const noexcept { return std::hash<std::string_view>{}(text); }
    };

    struct Game {
        CrosstableGame result;
        std::uint32_t date;
        std::uint16_t white_elo;
        std::uint16_t black_elo;
    };

    std::uint32_t player(std::string_view name);

    std::size_t maximum_;
    std::unordered_map<std::string, std::uint32_t, TextHash, std::equal_to<>> indexes_;
    std::vector<std::string> names_;
    std::vector<Game> games_;
    std::uint64_t unnamed_ = 0;
};

}
