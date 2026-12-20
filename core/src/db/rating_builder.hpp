#pragma once

#include <chesscore/rating_pool.hpp>

#include "game/game_columns.hpp"

#include <unordered_map>

namespace chesscore::detail {

class RatingBuilder {
public:
    void add(const CatalogHeaders& game);
    void merge(RatingBuilder other, std::stop_token stop);
    [[nodiscard]] RatingPool finish(std::uint32_t minimum_games, std::stop_token stop);

private:
    struct TextHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view text) const noexcept { return std::hash<std::string_view>{}(text); }
    };

    std::uint32_t player(std::string_view name);

    std::unordered_map<std::string, std::uint32_t, TextHash, std::equal_to<>> indexes_;
    std::vector<std::string> names_;
    std::vector<RatedGame> games_;
    std::uint64_t unfinished_ = 0;
    std::uint64_t unnamed_ = 0;
};

}
