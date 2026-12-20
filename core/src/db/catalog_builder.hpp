#pragma once

#include <chesscore/game_catalog.hpp>

#include "game/game_columns.hpp"

#include <unordered_map>
#include <unordered_set>

namespace chesscore::detail {

class CatalogBuilder {
public:
    void add(const CatalogHeaders& game);
    void merge(CatalogBuilder other, std::stop_token stop);
    [[nodiscard]] GameCatalog finish(std::stop_token stop);

private:
    struct TextHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view text) const noexcept { return std::hash<std::string_view>{}(text); }
    };

    struct EventView {
        std::string_view event;
        std::string_view site;
        std::uint32_t edition;

        EventView(std::string_view name, std::string_view location, std::uint32_t date) : event(name), site(location), edition(date) {}
        EventView(const TournamentKey& key) : EventView(key.event, key.site, key.edition) {}
        bool operator==(const EventView&) const = default;
    };

    struct EventHash {
        using is_transparent = void;
        std::size_t operator()(EventView key) const noexcept;
    };

    struct EventEqual {
        using is_transparent = void;
        bool operator()(EventView lhs, EventView rhs) const noexcept { return lhs == rhs; }
    };

    struct EventStats {
        TournamentSummary summary;
        std::unordered_set<std::string, TextHash, std::equal_to<>> rounds;
    };

    void add_player(std::string_view name, std::uint16_t elo, std::uint32_t date, Result result, bool white, bool count_game);

    std::unordered_map<std::string, PlayerSummary, TextHash, std::equal_to<>> players_;
    std::unordered_map<TournamentKey, EventStats, EventHash, EventEqual> tournaments_;
};

}
