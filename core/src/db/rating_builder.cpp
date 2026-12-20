#include "rating_builder.hpp"

#include <algorithm>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace chesscore::detail {
namespace {

constexpr auto none = std::numeric_limits<std::uint32_t>::max();

void check_cancelled(std::size_t count, std::stop_token stop)
{
    if ((count & 65535) == 0 && stop.stop_requested()) throw std::runtime_error("rating pool cancelled");
}

// Tarjan's strongly connected components, with an explicit stack because chains can span every player.
std::vector<std::uint32_t> comparable_groups(std::size_t players, std::span<const RatedGame> games, std::stop_token stop)
{
    std::vector<std::uint64_t> starts(players + 1);
    const auto each_edge = [&](auto visit) {
        std::size_t count = 0;
        for (const auto& game : games) {
            check_cancelled(count++, stop);
            if (game.result != RatedResult::white_win) visit(game.white, game.black);
            if (game.result != RatedResult::black_win) visit(game.black, game.white);
        }
    };
    each_edge([&](std::uint32_t from, std::uint32_t) { ++starts[from + 1]; });
    for (std::size_t i = 0; i < players; ++i) starts[i + 1] += starts[i];
    std::vector<std::uint32_t> targets(starts.back());
    auto next = starts;
    each_edge([&](std::uint32_t from, std::uint32_t to) { targets[next[from]++] = to; });
    next.assign(starts.begin(), starts.end());

    std::vector<std::uint32_t> group(players, none), order(players, none), low(players), open, path;
    std::uint32_t visited = 0, groups = 0;
    for (std::uint32_t root = 0; root < players; ++root) {
        if (order[root] != none) continue;
        path.push_back(root);
        while (!path.empty()) {
            const auto at = path.back();
            if (order[at] == none) {
                check_cancelled(visited, stop);
                order[at] = low[at] = visited++;
                open.push_back(at);
            }
            if (next[at] < starts[at + 1]) {
                const auto to = targets[next[at]++];
                if (order[to] == none) path.push_back(to);
                else if (group[to] == none) low[at] = std::min(low[at], order[to]);
                continue;
            }
            path.pop_back();
            if (!path.empty()) low[path.back()] = std::min(low[path.back()], low[at]);
            if (low[at] != order[at]) continue;
            for (auto member = none; member != at;) {
                member = open.back();
                open.pop_back();
                group[member] = groups;
            }
            ++groups;
        }
    }
    return group;
}

}

std::uint32_t RatingBuilder::player(std::string_view name)
{
    const auto found = indexes_.find(name);
    if (found != indexes_.end()) return found->second;
    const auto index = static_cast<std::uint32_t>(names_.size());
    names_.emplace_back(name);
    indexes_.emplace(names_.back(), index);
    return index;
}

void RatingBuilder::add(const CatalogHeaders& game)
{
    const auto known = [](std::string_view name) { return !name.empty() && name != "?"; };
    if (!known(game.white) || !known(game.black) || game.white == game.black) {
        ++unnamed_;
        return;
    }
    RatedResult result{};
    switch (game.result) {
    case Result::unfinished: ++unfinished_; return;
    case Result::white_win: result = RatedResult::white_win; break;
    case Result::draw: result = RatedResult::draw; break;
    case Result::black_win: result = RatedResult::black_win; break;
    }
    const auto white = player(game.white);
    games_.push_back({white, player(game.black), result});
}

void RatingBuilder::merge(RatingBuilder other, std::stop_token stop)
{
    std::vector<std::uint32_t> indexes;
    indexes.reserve(other.names_.size());
    for (const auto& name : other.names_) {
        check_cancelled(indexes.size(), stop);
        indexes.push_back(player(name));
    }
    games_.reserve(games_.size() + other.games_.size());
    for (const auto& game : other.games_) games_.push_back({indexes[game.white], indexes[game.black], game.result});
    unfinished_ += other.unfinished_;
    unnamed_ += other.unnamed_;
}

RatingPool RatingBuilder::finish(std::uint32_t minimum_games, std::stop_token stop)
{
    RatingPool pool;
    pool.unfinished = unfinished_;
    pool.unnamed = unnamed_;
    const auto total = games_.size();
    std::vector<std::uint64_t> counts;
    // Leaving out a player takes games from others, so both rules repeat until neither removes a game.
    for (std::size_t before = 0; before != games_.size();) {
        if (minimum_games > 1) {
            for (std::size_t last = 0; last != games_.size();) {
                last = games_.size();
                if (stop.stop_requested()) throw std::runtime_error("rating pool cancelled");
                counts.assign(names_.size(), 0);
                for (const auto& game : games_) {
                    ++counts[game.white];
                    ++counts[game.black];
                }
                std::erase_if(games_, [&](const RatedGame& game) {
                    return counts[game.white] < minimum_games || counts[game.black] < minimum_games;
                });
            }
        }
        before = games_.size();
        const auto group = comparable_groups(names_.size(), games_, stop);
        counts.assign(names_.size(), 0);
        for (const auto& game : games_)
            if (group[game.white] == group[game.black]) ++counts[group[game.white]];
        const auto chosen = static_cast<std::uint32_t>(std::ranges::max_element(counts) - counts.begin());
        std::erase_if(games_, [&](const RatedGame& game) { return group[game.white] != chosen || group[game.black] != chosen; });
    }

    std::vector<std::uint32_t> indexes(names_.size(), none);
    for (const auto& game : games_) indexes[game.white] = indexes[game.black] = 0;
    for (std::size_t i = 0; i < names_.size(); ++i) {
        if (indexes[i] == none) continue;
        indexes[i] = static_cast<std::uint32_t>(pool.players.size());
        pool.players.push_back({std::move(names_[i])});
    }
    pool.games.reserve(games_.size());
    for (const auto& game : games_) {
        const RatedGame rated{indexes[game.white], indexes[game.black], game.result};
        auto& white = pool.players[rated.white];
        auto& black = pool.players[rated.black];
        switch (rated.result) {
        case RatedResult::white_win: ++white.wins; ++black.losses; break;
        case RatedResult::draw: ++white.draws; ++black.draws; break;
        case RatedResult::black_win: ++white.losses; ++black.wins; break;
        }
        pool.games.push_back(rated);
    }
    pool.other_players = names_.size() - pool.players.size();
    pool.other_games = total - pool.games.size();
    return pool;
}

}

std::expected<void, std::string> chesscore::write_rating_games(const RatingPool& pool,
    const std::filesystem::path& destination, std::stop_token stop)
{
    std::ofstream file(destination, std::ios::binary | std::ios::trunc);
    std::string text;
    constexpr std::size_t block = 1024 * 1024;
    text.reserve(block + 256);
    for (const auto& game : pool.games) {
        const auto* result = game.result == RatedResult::draw ? "1/2-1/2" : game.result == RatedResult::white_win ? "1-0" : "0-1";
        text.append("[White \"").append(std::to_string(game.white)).append("\"]\n[Black \"").append(std::to_string(game.black))
            .append("\"]\n[Result \"").append(result).append("\"]\n\n").append(result).append("\n\n");
        if (text.size() < block) continue;
        if (stop.stop_requested()) return std::unexpected("rating pool cancelled");
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        text.clear();
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    if (!file) return std::unexpected("cannot write the results for the rating program");
    return {};
}
