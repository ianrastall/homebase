#include "catalog_builder.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace chesscore::detail {
namespace {

void include_date(DateRange& dates, std::uint32_t date)
{
    if (!date) return;
    if (!dates.first || date < dates.first) dates.first = date;
    dates.last = std::max(dates.last, date);
}

void include_rating(PlayerSummary& player, std::uint16_t rating)
{
    if (!rating) return;
    if (!player.minimum_elo || rating < player.minimum_elo) player.minimum_elo = rating;
    player.maximum_elo = std::max(player.maximum_elo, rating);
}

void add_score(ColorScore& total, const ColorScore& part)
{
    total.wins += part.wins;
    total.draws += part.draws;
    total.losses += part.losses;
    total.unfinished += part.unfinished;
}

void check_cancelled(std::size_t count, std::stop_token stop)
{
    if ((count & 4095) == 0 && stop.stop_requested()) throw std::runtime_error("catalog cancelled");
}

}

std::size_t CatalogBuilder::EventHash::operator()(EventView key) const noexcept
{
    const TextHash hash;
    const auto combine = [](std::size_t first, std::size_t second) {
        return first ^ (second + 0x9e3779b9u + (first << 6) + (first >> 2));
    };
    return combine(combine(hash(key.event), hash(key.site)), std::hash<std::uint32_t>{}(key.edition));
}

void CatalogBuilder::add_player(std::string_view name, std::uint16_t elo, std::uint32_t date,
    Result result, bool white, bool count_game)
{
    if (name.empty()) return;
    auto found = players_.find(name);
    if (found == players_.end()) found = players_.try_emplace(std::string(name)).first;
    auto& player = found->second;
    if (count_game) ++player.games;
    auto& score = white ? player.white : player.black;
    switch (result) {
    case Result::unfinished: ++score.unfinished; break;
    case Result::draw: ++score.draws; break;
    case Result::white_win: ++(white ? score.wins : score.losses); break;
    case Result::black_win: ++(white ? score.losses : score.wins); break;
    }
    include_rating(player, elo);
    include_date(player.dates, date);
}

void CatalogBuilder::add(const CatalogHeaders& game)
{
    add_player(game.white, game.white_elo, game.date, game.result, true, true);
    add_player(game.black, game.black_elo, game.date, game.result, false, game.white != game.black);
    if (game.event.empty()) return;
    const EventView key(game.event, game.site, game.edition);
    auto found = tournaments_.find(key);
    if (found == tournaments_.end()) {
        found = tournaments_.try_emplace(TournamentKey{std::string(key.event), std::string(key.site), key.edition}).first;
    }
    ++found->second.summary.games;
    include_date(found->second.summary.dates, game.date);
    auto& rounds = found->second.rounds;
    if (!game.round.empty() && !rounds.contains(game.round)) rounds.emplace(game.round);
}

void CatalogBuilder::merge(CatalogBuilder other, std::stop_token stop)
{
    std::size_t visited = 0;
    while (!other.players_.empty()) {
        check_cancelled(visited++, stop);
        auto entry = players_.insert(other.players_.extract(other.players_.begin()));
        if (entry.inserted) continue;
        const auto& part = entry.node.mapped();
        auto& total = entry.position->second;
        total.games += part.games;
        add_score(total.white, part.white);
        add_score(total.black, part.black);
        include_rating(total, part.minimum_elo);
        include_rating(total, part.maximum_elo);
        include_date(total.dates, part.dates.first);
        include_date(total.dates, part.dates.last);
    }
    while (!other.tournaments_.empty()) {
        check_cancelled(visited++, stop);
        auto entry = tournaments_.insert(other.tournaments_.extract(other.tournaments_.begin()));
        if (entry.inserted) continue;
        auto& part = entry.node.mapped();
        auto& total = entry.position->second;
        total.summary.games += part.summary.games;
        include_date(total.summary.dates, part.summary.dates.first);
        include_date(total.summary.dates, part.summary.dates.last);
        total.rounds.merge(part.rounds);
    }
}

GameCatalog CatalogBuilder::finish(std::stop_token stop)
{
    GameCatalog catalog;
    catalog.players.reserve(players_.size());
    catalog.tournaments.reserve(tournaments_.size());
    while (!players_.empty()) {
        check_cancelled(catalog.players.size(), stop);
        auto entry = players_.extract(players_.begin());
        auto& player = catalog.players.emplace_back(std::move(entry.mapped()));
        player.name = std::move(entry.key());
    }
    while (!tournaments_.empty()) {
        check_cancelled(catalog.tournaments.size(), stop);
        auto entry = tournaments_.extract(tournaments_.begin());
        auto& tournament = catalog.tournaments.emplace_back(std::move(entry.mapped().summary));
        tournament.key = std::move(entry.key());
        tournament.rounds = entry.mapped().rounds.size();
    }
    std::size_t comparisons = 0;
    std::ranges::sort(catalog.players, [&](const PlayerSummary& left, const PlayerSummary& right) {
        check_cancelled(comparisons++, stop);
        return left.games != right.games ? left.games > right.games : left.name < right.name;
    });
    std::ranges::sort(catalog.tournaments, [&](const TournamentSummary& left, const TournamentSummary& right) {
        check_cancelled(comparisons++, stop);
        const auto left_date = std::max(left.dates.last, left.key.edition);
        const auto right_date = std::max(right.dates.last, right.key.edition);
        if (left_date != right_date) return left_date > right_date;
        return std::tie(left.key.event, left.key.site, left.key.edition) < std::tie(right.key.event, right.key.site, right.key.edition);
    });
    return catalog;
}

}
