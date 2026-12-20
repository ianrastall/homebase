#include <chesscore/uci.hpp>

#include "game.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>

namespace chesscore {
namespace {

std::string_view token(std::string_view& input)
{
    const auto first = input.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        input = {};
        return {};
    }
    input.remove_prefix(first);
    const auto word = input.substr(0, input.find_first_of(" \t\r\n"));
    input.remove_prefix(word.size());
    return word;
}

template<typename Number>
bool number(std::string_view text, Number& value)
{
    if (text.starts_with('+')) text.remove_prefix(1);
    if (text.empty()) return false;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

bool winning_mate(EngineScore score) { return score.value > 0 || (score.value == 0 && score.winning_mate_zero); }

bool valid_uci_move(std::string_view text)
{
    const auto square = [](char file, char rank) { return file >= 'a' && file <= 'h' && rank >= '1' && rank <= '8'; };
    return (text.size() == 4 || text.size() == 5) && square(text[0], text[1]) && square(text[2], text[3]) &&
        (text.size() == 4 || std::string_view("nbrq").contains(text[4]));
}

}

std::optional<UciInfo> parse_uci_info(std::string_view line)
{
    if (token(line) != "info") return {};
    UciInfo info{-1, 1, {}, 0, false, {}};
    bool scored = false;
    for (auto field = token(line); !field.empty(); field = token(line)) {
        if (field == "string") return {};
        if (field == "depth" && !number(token(line), info.depth)) return {};
        if (field == "multipv" && !number(token(line), info.multipv)) return {};
        if (field == "nps" && !number(token(line), info.nodes_per_second)) return {};
        if (field == "score") {
            const auto kind = token(line);
            if ((kind != "cp" && kind != "mate") || !number(token(line), info.score.value) ||
                info.score.value < -100'000 || info.score.value > 100'000) return {};
            info.score.mate = kind == "mate";
            scored = true;
        }
        if (field == "lowerbound" || field == "upperbound") info.bounded = true;
        if (field == "pv") {
            const auto first = line.find_first_not_of(" \t");
            if (first != std::string_view::npos) info.pv = line.substr(first);
            break;
        }
    }
    if (!scored || info.depth < 0 || info.multipv < 1) return {};
    return info;
}

EngineScore white_score(EngineScore score, bool white_to_move)
{
    if (!white_to_move) {
        score.value = -score.value;
        if (score.mate && score.value == 0) score.winning_mate_zero = !score.winning_mate_zero;
    }
    return score;
}

std::string evaluation_text(EngineScore score)
{
    if (score.mate) {
        if (score.value == 0) return winning_mate(score) ? "#0" : "#-0";
        return std::format("#{}", score.value);
    }
    return std::format("{:+.2f}", static_cast<double>(score.value) / 100);
}

std::optional<EngineScore> read_evaluation(std::string_view comment)
{
    constexpr std::string_view prefix = "[%eval ";
    const auto begin = comment.find(prefix);
    if (begin == std::string_view::npos) return {};
    auto value = comment.substr(begin + prefix.size());
    const auto closing = value.find(']');
    if (closing == std::string_view::npos) return {};
    value = value.substr(0, closing);
    value = value.substr(0, value.find_first_of(", \t"));
    if (value.starts_with('#')) {
        value.remove_prefix(1);
        int mate = 0;
        if (!number(value, mate) || mate < -100'000 || mate > 100'000) return {};
        return EngineScore{mate, true, !value.starts_with('-')};
    }
    double pawns = 0;
    if (!number(value, pawns) || !std::isfinite(pawns) || std::abs(pawns) > 1000) return {};
    return EngineScore{static_cast<int>(std::round(pawns * 100))};
}

int white_evaluation_share(EngineScore score)
{
    if (score.mate) return winning_mate(score) ? 100 : 0;
    return static_cast<int>(std::round(50 + 49 * std::tanh(static_cast<double>(score.value) / 400)));
}

int move_quality_nag(EngineScore best, EngineScore played)
{
    const auto comparable = [](EngineScore score) {
        if (score.mate) return winning_mate(score) ? 30'000 : -30'000;
        return std::clamp(score.value, -1000, 1000);
    };
    const auto loss = comparable(best) - comparable(played);
    if (loss >= 250) return 4;
    if (loss >= 120) return 2;
    if (loss >= 60) return 6;
    return 0;
}

std::string format_uci_pv(std::string_view fen, bool chess960, std::string_view pv)
{
    using namespace detail;
    Replay replay({{"FEN", std::string(fen)}, {"Variant", chess960 ? "Chess960" : "Standard"}});
    std::string notation;
    for (int ply = 0; ply < 24; ++ply) {
        const auto uci = token(pv);
        if (!valid_uci_move(uci)) break;
        const auto& board = replay.board();
        const auto move = chess::uci::uciToMove(board, uci);
        if (!replay.legal(move)) break;
        if (ply > 0) notation += ' ';
        if (board.sideToMove() == chess::Color::WHITE) notation += std::to_string(board.fullMoveNumber()) + ". ";
        else if (ply == 0) notation += std::to_string(board.fullMoveNumber()) + "... ";
        notation += chess::uci::moveToSan(board, move);
        replay.apply(move);
    }
    return notation;
}

}
