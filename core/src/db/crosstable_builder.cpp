#include "crosstable_builder.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numeric>
#include <tuple>

namespace chesscore::detail {

std::uint32_t CrosstableBuilder::player(std::string_view name)
{
    const auto found = indexes_.find(name);
    if (found != indexes_.end()) return found->second;
    if (names_.size() == maximum_) throw TooManyPlayers{};
    const auto index = static_cast<std::uint32_t>(names_.size());
    names_.emplace_back(name);
    indexes_.emplace(names_.back(), index);
    return index;
}

void CrosstableBuilder::add(const CatalogHeaders& game, std::uint32_t ordinal)
{
    const auto known = [](std::string_view name) { return !name.empty() && name != "?"; };
    if (!known(game.white) || !known(game.black) || game.white == game.black) {
        ++unnamed_;
        return;
    }
    std::uint32_t round = 0;
    const auto* end = game.round.data() + game.round.size();
    if (const auto parsed = std::from_chars(game.round.data(), end, round); parsed.ec != std::errc{} || parsed.ptr != end) round = 0;
    const auto white = player(game.white);
    const std::uint8_t points = game.result == Result::white_win ? 2 : game.result == Result::draw ? 1 : 0;
    games_.push_back({{white, player(game.black), ordinal, round, points, game.result != Result::unfinished},
        game.date, game.white_elo, game.black_elo});
}

void CrosstableBuilder::merge(CrosstableBuilder other)
{
    std::vector<std::uint32_t> indexes;
    indexes.reserve(other.names_.size());
    for (const auto& name : other.names_) indexes.push_back(player(name));
    games_.reserve(games_.size() + other.games_.size());
    for (auto game : other.games_) {
        game.result.white = indexes[game.result.white];
        game.result.black = indexes[game.result.black];
        games_.push_back(game);
    }
    unnamed_ += other.unnamed_;
}

Crosstable CrosstableBuilder::finish()
{
    std::ranges::sort(games_, {}, [](const Game& game) {
        return std::tuple(game.result.round == 0, game.result.round, game.date, game.result.ordinal);
    });

    struct Standing {
        CrosstablePlayer player;
        std::uint32_t wins = 0;
        std::uint64_t opponent_elo = 0;
        std::uint32_t rated = 0;
        std::uint32_t rated_half_points = 0;
    };
    const auto count = names_.size();
    std::vector<Standing> standings(count);
    for (std::size_t i = 0; i < count; ++i) standings[i].player.name = std::move(names_[i]);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs;
    pairs.reserve(games_.size());
    for (const auto& game : games_) {
        const auto score = [&](std::uint32_t self, std::uint32_t half_points, std::uint16_t elo, std::uint16_t opponent_elo) {
            auto& standing = standings[self];
            if (!standing.player.elo) standing.player.elo = elo;
            if (!game.result.finished) return;
            ++standing.player.games;
            standing.player.half_points += half_points;
            standing.wins += half_points == 2;
            if (!opponent_elo) return;
            standing.opponent_elo += opponent_elo;
            ++standing.rated;
            standing.rated_half_points += half_points;
        };
        const std::uint32_t points = game.result.white_half_points;
        score(game.result.white, points, game.white_elo, game.black_elo);
        score(game.result.black, 2 - points, game.black_elo, game.white_elo);
        pairs.emplace_back(std::minmax(game.result.white, game.result.black));
    }
    std::ranges::sort(pairs);
    const auto met = static_cast<std::size_t>(std::ranges::unique(pairs).begin() - pairs.begin());

    Crosstable table;
    table.unnamed = unnamed_;
    table.round_robin = count > 1 && met * 10 >= count * (count - 1) / 2 * 6;
    for (const auto& game : games_) {
        if (!game.result.finished) continue;
        const std::uint32_t points = game.result.white_half_points;
        auto& white = standings[game.result.white].player;
        auto& black = standings[game.result.black].player;
        white.tiebreak += black.half_points / 2.0 * (table.round_robin ? points / 2.0 : 1.0);
        black.tiebreak += white.half_points / 2.0 * (table.round_robin ? (2 - points) / 2.0 : 1.0);
    }
    for (auto& standing : standings) {
        if (!standing.rated) continue;
        // The Elo difference that predicts the score, limited to 800 points for perfect scores.
        const double share = standing.rated_half_points / (2.0 * standing.rated);
        const double difference = share <= 0.01 ? -800 : share >= 0.99 ? 800 : 400 * std::log10(share / (1 - share));
        standing.player.performance = std::max(1, static_cast<int>(std::lround(static_cast<double>(standing.opponent_elo) / standing.rated + difference)));
    }

    std::vector<std::uint32_t> order(count);
    std::iota(order.begin(), order.end(), 0u);
    std::ranges::sort(order, [&](std::uint32_t left, std::uint32_t right) {
        const auto& a = standings[left];
        const auto& b = standings[right];
        if (a.player.half_points != b.player.half_points) return a.player.half_points > b.player.half_points;
        if (a.player.tiebreak != b.player.tiebreak) return a.player.tiebreak > b.player.tiebreak;
        if (a.wins != b.wins) return a.wins > b.wins;
        return a.player.name < b.player.name;
    });
    std::vector<std::uint32_t> places(count);
    table.players.reserve(count);
    for (const auto index : order) {
        places[index] = static_cast<std::uint32_t>(table.players.size());
        table.players.push_back(std::move(standings[index].player));
    }
    table.games.reserve(games_.size());
    for (const auto& game : games_) {
        auto& placed = table.games.emplace_back(game.result);
        placed.white = places[placed.white];
        placed.black = places[placed.black];
    }
    return table;
}

}
