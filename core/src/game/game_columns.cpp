#include "game_columns.hpp"

#include <chesscore/game_table.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <stdexcept>

namespace chesscore {
namespace {

constexpr std::array columns{
    GameColumn{"White", "White", true}, GameColumn{"WhiteElo", "White Elo", true},
    GameColumn{"Black", "Black", true}, GameColumn{"BlackElo", "Black Elo", true},
    GameColumn{"Result", "Result", true}, GameColumn{"PlyCount", "Ply", true},
    GameColumn{"ECO", "ECO", true}, GameColumn{"Opening", "Opening", true},
    GameColumn{"Variation", "Variation", true}, GameColumn{"Event", "Event", true},
    GameColumn{"Site", "Site", true}, GameColumn{"Date", "Date", true},
    GameColumn{"Round", "Round", true}, GameColumn{"Board", "Board", false},
    GameColumn{"Variant", "Variant", false}, GameColumn{"@Chess960", "Chess960 Start", false},
    GameColumn{"EventDate", "Event Date", false}, GameColumn{"EventRounds", "Event Rounds", false},
    GameColumn{"EventType", "Event Type", false}, GameColumn{"EventCountry", "Event Country", false},
    GameColumn{"WhiteTitle", "White Title", false}, GameColumn{"BlackTitle", "Black Title", false},
    GameColumn{"WhiteFideId", "White FIDE ID", false}, GameColumn{"BlackFideId", "Black FIDE ID", false},
    GameColumn{"WhiteTeam", "White Team", false}, GameColumn{"BlackTeam", "Black Team", false},
    GameColumn{"WhiteFideFed", "White Federation", false}, GameColumn{"BlackFideFed", "Black Federation", false},
    GameColumn{"WhiteUSCF", "White USCF", false}, GameColumn{"BlackUSCF", "Black USCF", false},
    GameColumn{"WhiteType", "White Type", false}, GameColumn{"BlackType", "Black Type", false},
    GameColumn{"WhiteNA", "White Network Address", false}, GameColumn{"BlackNA", "Black Network Address", false},
    GameColumn{"SubVariation", "Subvariation", false}, GameColumn{"NIC", "NIC", false},
    GameColumn{"TimeControl", "Time Control", false}, GameColumn{"Termination", "Termination", false},
    GameColumn{"Mode", "Mode", false}, GameColumn{"UTCDate", "UTC Date", false},
    GameColumn{"UTCTime", "UTC Time", false}, GameColumn{"Time", "Local Time", false},
    GameColumn{"Annotator", "Annotator", false}, GameColumn{"Source", "Source", false},
    GameColumn{"SourceDate", "Source Date", false}, GameColumn{"FEN", "Starting FEN", false},
    GameColumn{"SetUp", "SetUp", false}, GameColumn{"Link", "Link", false}
};

}

std::span<const GameColumn> game_columns() noexcept { return columns; }

namespace detail {
namespace {

std::string_view take(std::string_view& bytes, std::size_t size)
{
    if (size > bytes.size()) {
        throw std::runtime_error("truncated binary game metadata");
    }
    const auto value = bytes.substr(0, size);
    bytes.remove_prefix(size);
    return value;
}

std::uint32_t u32(std::string_view& bytes)
{
    const auto value = take(bytes, 4);
    std::uint32_t number = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        number |= static_cast<std::uint32_t>(static_cast<unsigned char>(value[shift / 8])) << shift;
    }
    return number;
}

bool known(std::string_view text)
{
    return !text.empty() && text != "-" && text.find_first_not_of("?. \t") != std::string_view::npos;
}

int scharnagl(std::string_view fen)
{
    // Only derive an ID from a complete starting array, never from an arbitrary study position.
    constexpr std::string_view middle = "/pppppppp/8/8/8/8/PPPPPPPP/";
    if (fen.size() <= 16 + middle.size() || fen.substr(8, middle.size()) != middle ||
        !fen.substr(16 + middle.size()).starts_with(" w ")) {
        return -1;
    }
    const auto back = fen.substr(8 + middle.size(), 8);
    for (std::size_t i = 0; i < back.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(back[i])) != fen[i]) {
            return -1;
        }
    }
    const auto first = back.find('B');
    const auto last = back.rfind('B');
    if (first == std::string_view::npos || (first % 2) == (last % 2)) {
        return -1;
    }
    const auto light = first % 2 == 1 ? first : last;
    const auto dark = first % 2 == 0 ? first : last;
    std::array<char, 6> rest{};
    std::size_t length = 0;
    for (std::size_t i = 0; i < back.size(); ++i) {
        if (i != light && i != dark) {
            rest[length++] = back[i];
        }
    }
    const std::string_view middleRank(rest.data(), rest.size());
    const auto queen = middleRank.find('Q');
    if (queen == std::string_view::npos) {
        return -1;
    }
    std::array<char, 5> five{};
    length = 0;
    for (std::size_t i = 0; i < rest.size(); ++i) {
        if (i != queen) {
            five[length++] = rest[i];
        }
    }
    unsigned knights = 0;
    std::string_view remaining = "RKR";
    for (std::size_t i = 0; i < five.size(); ++i) {
        if (five[i] == 'N') {
            knights |= 1u << i;
        } else if (remaining.empty() || five[i] != remaining.front()) {
            return -1;
        } else {
            remaining.remove_prefix(1);
        }
    }
    constexpr std::array<unsigned, 10> pairs{3, 5, 9, 17, 6, 10, 18, 12, 20, 24};
    const auto pair = std::ranges::find(pairs, knights);
    if (pair == pairs.end() || !remaining.empty()) {
        return -1;
    }
    auto rights = fen.substr(19 + middle.size());
    rights = rights.substr(0, rights.find(' '));
    const auto leftRook = static_cast<char>('A' + back.find('R'));
    const auto rightRook = static_cast<char>('A' + back.rfind('R'));
    const auto has = [rights](char standard, char file) {
        return rights.contains(standard) || rights.contains(file);
    };
    if (rights.size() != 4 || !has('K', rightRook) || !has('Q', leftRook) ||
        !has('k', static_cast<char>(std::tolower(static_cast<unsigned char>(rightRook)))) ||
        !has('q', static_cast<char>(std::tolower(static_cast<unsigned char>(leftRook))))) {
        return -1;
    }
    return static_cast<int>(light / 2 + 4 * (dark / 2) + 16 * queen + 96 * static_cast<std::size_t>(pair - pairs.begin()));
}

unsigned mainline_plies(std::string_view moves, std::uint32_t resultIndex)
{
    unsigned plies = 0;
    unsigned depth = 0;
    for (std::uint32_t event = 0; event < resultIndex; ++event) {
        const auto raw = static_cast<unsigned char>(take(moves, 1).front());
        if ((raw & 1) == 0) {
            take(moves, 1);
            if (depth == 0) {
                ++plies;
            }
            continue;
        }
        switch (static_cast<EventKind>(raw)) {
        case EventKind::branch:
            ++depth;
            break;
        case EventKind::end_branch:
            if (depth == 0) {
                throw std::runtime_error("invalid variation in game metadata");
            }
            --depth;
            break;
        case EventKind::nag:
            take(moves, 2);
            break;
        case EventKind::comment:
        case EventKind::line_comment: {
            const auto length = u32(moves);
            take(moves, length);
            break;
        }
        default:
            throw std::runtime_error("invalid event in game metadata");
        }
    }
    return plies;
}

TagView read_tag(std::string_view& body)
{
    const auto nameSize = u32(body);
    const auto name = take(body, nameSize);
    const auto valueSize = u32(body);
    return {name, take(body, valueSize)};
}

unsigned positive_number(std::string_view text, unsigned maximum)
{
    if (text.empty()) return 0;
    unsigned value = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end && value <= maximum ? value : 0;
}

std::uint32_t catalog_date(std::string_view text)
{
    if (text.size() < 4 || (text.size() > 4 && text[4] != '.')) return 0;
    const auto year = positive_number(text.substr(0, 4), 9999);
    if (year == 0) return 0;
    const auto month = text.size() >= 7 ? positive_number(text.substr(5, 2), 12) : 0;
    const auto day = month && text.size() == 10 && text[7] == '.' ? positive_number(text.substr(8, 2), 31) : 0;
    return year * 10000 + month * 100 + day;
}

std::string_view catalog_round(std::string_view text)
{
    if (!known(text)) return {};
    const auto prefix = text.substr(0, text.find('.'));
    if (prefix.empty() || prefix.find_first_not_of("0123456789") != std::string_view::npos) return text;
    const auto significant = prefix.find_first_not_of('0');
    return prefix.substr(significant == std::string_view::npos ? prefix.size() - 1 : significant);
}

}

std::uint32_t HeaderProjection::read_prefix(std::string_view& body)
{
    const auto count = u32(body);
    const auto result = static_cast<unsigned char>(take(body, 1).front());
    resultIndex_ = u32(body);
    if (count > max_game_events || resultIndex_ > max_game_events || result > static_cast<unsigned>(Result::draw)) {
        throw std::runtime_error("invalid game metadata");
    }
    result_ = static_cast<Result>(result);
    return count;
}

void HeaderProjection::reset(std::string_view body)
{
    const auto count = read_prefix(body);
    tags_.clear();
    for (std::uint32_t i = 0; i < count; ++i) {
        tags_.push_back(read_tag(body));
    }
    moves_ = body;
}

CatalogHeaders HeaderProjection::catalog_headers(std::string_view body)
{
    const auto count = read_prefix(body);
    std::string_view white, black, event, site, round, date, event_date, white_elo, black_elo;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto [name, value] = read_tag(body);
        const auto once = [value](std::string_view& field) { if (!field.data()) field = value; };
        if (name == "White") once(white);
        else if (name == "Black") once(black);
        else if (name == "Event") once(event);
        else if (name == "Site") once(site);
        else if (name == "Round") once(round);
        else if (name == "Date") once(date);
        else if (name == "EventDate") once(event_date);
        else if (name == "WhiteElo") once(white_elo);
        else if (name == "BlackElo") once(black_elo);
    }
    const auto text = [](std::string_view field) { return known(field) ? field : std::string_view{}; };
    const auto played = catalog_date(date);
    const auto started = catalog_date(event_date);
    return {text(white), text(black), text(event), text(site), catalog_round(round), result_,
        static_cast<std::uint16_t>(positive_number(white_elo, 9999)), static_cast<std::uint16_t>(positive_number(black_elo, 9999)),
        played, started ? started : played / 10000 * 10000};
}

std::string_view HeaderProjection::sort_value(std::string_view body, std::string_view column, std::string& derived)
{
    if (column == "@Chess960" || column == "PlyCount" || column == "Opening" ||
        column == "WhiteFideFed" || column == "BlackFideFed") {
        reset(body);
        return value(column, derived);
    }
    const auto count = read_prefix(body);
    if (column == "Result") return result_text(result_);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto [name, text] = read_tag(body);
        if (name == column) return known(text) ? text : std::string_view{};
    }
    return {};
}

std::string_view HeaderProjection::header(std::string_view name) const
{
    const auto found = std::ranges::find(tags_, name, &TagView::first);
    return found == tags_.end() || !known(found->second) ? std::string_view{} : found->second;
}

std::string_view HeaderProjection::value(std::string_view column, std::string& derived) const
{
    if (column == "Result") {
        return result_text(result_);
    }
    if (column == "PlyCount") {
        const auto tagged = header(column);
        if (!tagged.empty() && tagged.find_first_not_of("0123456789") == std::string_view::npos) {
            return tagged;
        }
        derived = std::to_string(mainline_plies(moves_, resultIndex_));
        return derived;
    }
    if (column == "@Chess960") {
        if (!is_chess960(normalized_variant(header("Variant")))) {
            return {};
        }
        const auto number = scharnagl(header("FEN"));
        if (number >= 0) {
            derived = std::to_string(number);
            return derived;
        }
        for (const auto name : {"Scharnagl", "Chess960Start", "FRCPosition"}) {
            const auto candidate = header(name);
            if (candidate.empty()) {
                continue;
            }
            unsigned id = 0;
            const auto end = candidate.data() + candidate.size();
            const auto parsed = std::from_chars(candidate.data(), end, id);
            if (parsed.ec == std::errc{} && parsed.ptr == end && id < 960) {
                return candidate;
            }
        }
        return {};
    }
    if (const auto direct = header(column); !direct.empty()) {
        return direct;
    }
    if (column == "WhiteFideFed") {
        const auto federation = header("WhiteFederation");
        return federation.empty() ? header("WhiteFed") : federation;
    }
    if (column == "BlackFideFed") {
        const auto federation = header("BlackFederation");
        return federation.empty() ? header("BlackFed") : federation;
    }
    if (column == "Opening") {
        return header("ECOOpening");
    }
    return {};
}

}

}
