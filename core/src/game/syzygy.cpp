#include <chesscore/syzygy.hpp>

#include "game.hpp"

#include <tbprobe.h>

#include <algorithm>
#include <array>
#include <mutex>

namespace chesscore {
namespace {

struct Library {
    std::mutex mutex;
    std::filesystem::path directory;
    ~Library() { if (!directory.empty()) tb_free(); }
};

Library& library()
{
    static Library value;
    return value;
}

struct ProbePosition {
    explicit ProbePosition(const chess::Board& board)
        : white(board.us(chess::Color::WHITE).getBits()), black(board.us(chess::Color::BLACK).getBits()),
          kings(board.pieces(chess::PieceType::KING).getBits()), queens(board.pieces(chess::PieceType::QUEEN).getBits()),
          rooks(board.pieces(chess::PieceType::ROOK).getBits()), bishops(board.pieces(chess::PieceType::BISHOP).getBits()),
          knights(board.pieces(chess::PieceType::KNIGHT).getBits()), pawns(board.pieces(chess::PieceType::PAWN).getBits()),
          ep(board.enpassantSq() == chess::Square::NO_SQ ? 0 : static_cast<unsigned>(board.enpassantSq().index())),
          turn(board.sideToMove() == chess::Color::WHITE) {}

    unsigned wdl() const { return tb_probe_wdl(white, black, kings, queens, rooks, bishops, knights, pawns, 0, 0, ep, turn); }
    unsigned root(unsigned clock, unsigned* moves = nullptr) const
    {
        return tb_probe_root(white, black, kings, queens, rooks, bishops, knights, pawns, clock, 0, ep, turn, moves);
    }

    std::uint64_t white, black, kings, queens, rooks, bishops, knights, pawns;
    unsigned ep;
    bool turn;
};

TablebaseResult outcome(unsigned wdl)
{
    switch (wdl) {
    case TB_WIN: return TablebaseResult::win;
    case TB_CURSED_WIN: return TablebaseResult::cursed_win;
    case TB_DRAW: return TablebaseResult::draw;
    case TB_BLESSED_LOSS: return TablebaseResult::blessed_loss;
    case TB_LOSS: return TablebaseResult::loss;
    default: return TablebaseResult::unavailable;
    }
}

TablebaseResult move_result(const chess::Board& child, bool loaded, unsigned root_result)
{
    if (!chess::movegen::anylegalmoves(child)) return child.inCheck() ? TablebaseResult::win : TablebaseResult::draw;
    if (child.isInsufficientMaterial() || child.halfMoveClock() >= 100) return TablebaseResult::draw;
    if (!loaded) return TablebaseResult::unavailable;
    const ProbePosition position(child);
    // Zeroing moves start the clock again. Their successor's WDL is sufficient.
    if (child.halfMoveClock() == 0) {
        const auto wdl = position.wdl();
        return wdl == TB_RESULT_FAILED ? TablebaseResult::unavailable : outcome(TB_WIN - wdl);
    }
    if (root_result != TB_RESULT_FAILED) return outcome(TB_GET_WDL(root_result));
    // If the root is incomplete, an individual successor may still have its own tables.
    const auto wdl = position.wdl();
    if (wdl == TB_RESULT_FAILED) return TablebaseResult::unavailable;
    if (wdl != TB_WIN && wdl != TB_LOSS) return outcome(TB_WIN - wdl);
    const auto root = position.root(child.halfMoveClock());
    return root == TB_RESULT_FAILED ? TablebaseResult::unavailable : outcome(TB_WIN - TB_GET_WDL(root));
}

}

TablebaseProbe probe_syzygy(std::string_view fen, bool chess960, const std::filesystem::path& directory, std::stop_token stop)
{
    TablebaseProbe result;
    // Replay already normalizes Board FEN and handles Chess960 castling rights.
    const detail::Replay replay({{"FEN", std::string(fen)}, {"Variant", chess960 ? "Chess960" : "Standard"}});
    auto board = replay.board();
    constexpr std::uint64_t promotionRanks = 0xff000000000000ffULL;
    if (!board.castlingRights().isEmpty() || board.occ().count() > 7 || stop.stop_requested() ||
        (board.pieces(chess::PieceType::PAWN).getBits() & promotionRanks) != 0) return result;
    chess::Movelist legal;
    chess::movegen::legalmoves(legal, board);
    if (legal.empty()) {
        result.position = board.inCheck() ? TablebasePosition::checkmate : TablebasePosition::stalemate;
        return result;
    }
    result.position = TablebasePosition::moves;
    result.fifty_move_claim = board.halfMoveClock() >= 100;
    auto& files = library();
    const std::lock_guard lock(files.mutex);
    if (stop.stop_requested()) return {};
    if (files.directory != directory) {
        const auto path = directory.u8string();
        tb_init(reinterpret_cast<const char*>(path.c_str()));
        files.directory = directory;
    }
    const auto maxPieces = static_cast<int>(TB_LARGEST);
    std::array<unsigned, TB_MAX_MOVES> root_moves;
    root_moves.fill(TB_RESULT_FAILED);
    if (!result.fifty_move_claim && board.occ().count() <= maxPieces &&
        ProbePosition(board).root(board.halfMoveClock(), root_moves.data()) == TB_RESULT_FAILED) root_moves.fill(TB_RESULT_FAILED);
    result.moves.reserve(legal.size());
    for (const auto move : legal) {
        if (stop.stop_requested()) return {};
        const auto san = chess::uci::moveToSan(board, move);
        const auto uci = chess::uci::moveToUci(move);
        const char promotion = uci.size() == 5 ? uci.back() : '\0';
        const auto from = static_cast<unsigned>(move.from().index());
        const auto to = static_cast<unsigned>(move.to().index());
        const auto code = static_cast<unsigned>(promotion == '\0' ? 0 : std::string_view("qrbn").find(promotion) + 1);
        const auto root = std::ranges::find_if(root_moves, [&](unsigned row) {
            return row != TB_RESULT_FAILED && TB_GET_FROM(row) == from && TB_GET_TO(row) == to && TB_GET_PROMOTES(row) == code;
        });
        board.makeMove(move);
        const auto wdl = move_result(board, board.occ().count() <= maxPieces,
            root == root_moves.end() ? TB_RESULT_FAILED : *root);
        board.unmakeMove(move);
        result.moves.push_back({san, static_cast<int>(from), static_cast<int>(to), promotion, wdl});
    }
    std::ranges::stable_sort(result.moves, {}, &TablebaseMove::result);
    return result;
}

void reload_syzygy()
{
    auto& files = library();
    const std::lock_guard lock(files.mutex);
    if (!files.directory.empty()) tb_free();
    files.directory.clear();
}

}
