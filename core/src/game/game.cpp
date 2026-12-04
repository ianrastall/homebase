#include "game.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>

namespace chesscore::detail {
namespace {

constexpr int knight = static_cast<int>(chess::PieceType::KNIGHT);

}

std::string_view tag(const Tags& tags, std::string_view name)
{
    const auto found = std::ranges::find(tags, name, &Tags::value_type::first);
    return found == tags.end() ? std::string_view{} : std::string_view(found->second);
}

std::string_view result_text(Result result)
{
    constexpr std::array<std::string_view, 4> values{"*", "1-0", "0-1", "1/2-1/2"};
    return values.at(static_cast<std::size_t>(result));
}

std::uint16_t encode_move(chess::Move move)
{
    using chess::Move;
    if (move == Move::NULL_MOVE) {
        return 6 << 13;
    }
    int action = 0;
    if (move.typeOf() == Move::CASTLING) {
        action = 5;
    } else if (move.typeOf() == Move::PROMOTION) {
        action = static_cast<int>(move.promotionType()) - knight + 1;
    }
    return static_cast<std::uint16_t>((move.from().index() | (move.to().index() << 6) | (action << 12)) << 1);
}

Replay::Replay(const Tags& tags)
{
    const auto variant = tag(tags, "Variant");
    const auto fen = tag(tags, "FEN");
    std::string normalized;
    for (const unsigned char c : variant) {
        if (c != ' ' && c != '-' && c != '_') {
            normalized += static_cast<char>(std::tolower(c));
        }
    }
    const bool chess960 = normalized == "chess960" || normalized == "fischerandom" || normalized == "fischerrandom" || normalized == "frc";
    if (!normalized.empty() && normalized != "standard" && normalized != "chess" && !chess960) {
        throw std::runtime_error("unsupported Variant: " + std::string(variant));
    }
    if (fen.empty() && (chess960 || tag(tags, "SetUp") == "1")) {
        throw std::runtime_error("missing starting FEN");
    }
    if (chess960) {
        board_.set960(true);
    }
    if (!fen.empty()) {
        using namespace chess;
        const auto placement = fen.substr(0, fen.find(' '));
        if (std::ranges::count(placement, 'K') != 1 || std::ranges::count(placement, 'k') != 1 || !board_.setFen(fen)) {
            throw std::runtime_error("invalid starting FEN");
        }
        if (board_.isAttacked(board_.kingSq(~board_.sideToMove()), board_.sideToMove())) {
            throw std::runtime_error("invalid starting FEN: the side that just moved is in check");
        }
    }
}

chess::Move Replay::decode_move(std::uint16_t code) const
{
    using namespace chess;
    const int bits = code >> 1;
    const Square from(bits & 63);
    const Square to((bits >> 6) & 63);
    const int action = bits >> 12;
    if (action == 5) {
        return Move::make<Move::CASTLING>(from, to);
    }
    if (action >= 1 && action <= 4) {
        const PieceType promotion(static_cast<PieceType::underlying>(action - 1 + knight));
        return Move::make<Move::PROMOTION>(from, to, promotion);
    }
    if (action == 6 && (bits & 4095) == 0) {
        return Move::NULL_MOVE;
    }
    if (action != 0) {
        throw std::runtime_error("unknown binary move action");
    }
    if (to == board_.enpassantSq() && board_.at<PieceType>(from) == PieceType::PAWN) {
        return Move::make<Move::ENPASSANT>(from, to);
    }
    return Move::make<Move::NORMAL>(from, to);
}

void Replay::play(chess::Move move)
{
    if (move == chess::Move::NULL_MOVE) {
        if (board_.inCheck()) {
            throw std::runtime_error("analysis null move while in check");
        }
        board_.makeNullMove();
        preceding_ = move;
        return;
    }
    if (move == chess::Move::NO_MOVE || board_.at<chess::PieceType>(move.to()) == chess::PieceType::KING || !board_.isLegal(move)) {
        throw std::runtime_error("illegal move");
    }
    board_.makeMove(move);
    preceding_ = move;
}

void Replay::branch()
{
    if (preceding_ == chess::Move::NO_MOVE || continuations_.size() == max_variation_depth) {
        throw std::runtime_error("variation has no preceding move or exceeds the nesting limit");
    }
    continuations_.push_back({board_, preceding_});
    if (preceding_ == chess::Move::NULL_MOVE) {
        board_.unmakeNullMove();
    } else {
        board_.unmakeMove(preceding_);
    }
    preceding_ = chess::Move::NO_MOVE;
}

void Replay::end_branch()
{
    if (continuations_.empty() || preceding_ == chess::Move::NO_MOVE) {
        throw std::runtime_error("unmatched or empty variation");
    }
    board_ = std::move(continuations_.back().board);
    preceding_ = continuations_.back().preceding;
    continuations_.pop_back();
}

}
