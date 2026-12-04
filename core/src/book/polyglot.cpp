#include <chesscore/polyglot.hpp>

#include "game/game.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <span>
#include <sstream>
#include <stdexcept>

namespace chesscore {
namespace {

using namespace chess;
namespace fs = std::filesystem;

// Polyglot random array entries 772–779, indexed by the en passant file.
constexpr std::array<std::uint64_t, 8> enPassantKeys{
    0x70CC73D90BC26E24, 0xE21A6B35DF0C3AD7, 0x003A93D8B2806962, 0x1C99DED33CB890A1,
    0xCF3145DE0ADD4289, 0xD0E4427A5514FB72, 0x77C621CC9FB3A483, 0x67A34DAC4356550B
};

struct Position {
    Board board;
    std::uint64_t hash;
    std::string fen;
};

Position starting_position(std::string_view requested)
{
    if (requested.empty()) {
        Board initial;
        return {initial, initial.hash(), initial.getFen()};
    }
    std::istringstream fields{std::string(requested)};
    std::string pieces, side, castle, ep;
    if (!(fields >> pieces >> side >> castle >> ep) || castle.find_first_not_of("KQkq-") != std::string::npos) {
        throw std::runtime_error("enter a standard-chess FEN with placement, side, castling and en passant fields");
    }
    detail::Replay validated({{"FEN", std::string(requested)}});
    auto board = validated.board();
    auto hash = board.hash();
    auto fen = board.getFen();
    // Polyglot includes an en passant file even if every adjacent pawn is pinned.
    if (ep != "-" && board.enpassantSq() == Square::NO_SQ) {
        const Square square(ep);
        const auto capture_rank = board.sideToMove() == Color::WHITE ? Rank::RANK_6 : Rank::RANK_3;
        if (square != Square::NO_SQ && square.rank() == capture_rank && board.at(square) == Piece::NONE &&
            board.at(square.ep_square()) == Piece(PieceType::PAWN, ~board.sideToMove()) &&
            (attacks::pawn(~board.sideToMove(), square) & board.pieces(PieceType::PAWN, board.sideToMove()))) {
            hash ^= enPassantKeys.at(static_cast<std::size_t>(static_cast<int>(square.file())));
            // Locate the fourth field by delimiters, even when castling is also '-'.
            auto separator = fen.find(' ');
            separator = fen.find(' ', separator + 1);
            separator = fen.find(' ', separator + 1);
            fen.replace(separator + 1, 1, ep);
        }
    }
    return {std::move(board), hash, std::move(fen)};
}

template<std::size_t N>
std::uint64_t big_endian(const std::array<unsigned char, 16>& bytes, std::size_t start)
{
    std::uint64_t number = 0;
    for (std::size_t i = 0; i < N; ++i) {
        number = (number << 8) | bytes[start + i];
    }
    return number;
}

struct Entry {
    Move move;
    std::uint16_t weight;
    std::uint32_t learn;
};

Move decode_move(const Board& board, std::uint16_t value)
{
    const Square from((value >> 6) & 63);
    const Square to(value & 63);
    const int promotion = value >> 12;
    if (promotion >= 1 && promotion <= 4) {
        constexpr std::array types{PieceType::KNIGHT, PieceType::BISHOP, PieceType::ROOK, PieceType::QUEEN};
        return Move::make<Move::PROMOTION>(from, to, types[static_cast<std::size_t>(promotion - 1)]);
    }
    if (promotion != 0) {
        return Move::NO_MOVE;
    }
    if (board.at(from) == Piece(PieceType::KING, board.sideToMove()) &&
        board.at(to) == Piece(PieceType::ROOK, board.sideToMove())) {
        return Move::make<Move::CASTLING>(from, to);
    }
    if (to == board.enpassantSq() && board.at<PieceType>(from) == PieceType::PAWN) {
        return Move::make<Move::ENPASSANT>(from, to);
    }
    return Move::make<Move::NORMAL>(from, to);
}

class Book {
public:
    explicit Book(const fs::path& path) : file_(path, std::ios::binary)
    {
        if (!file_) {
            throw std::runtime_error("cannot open the Polyglot book");
        }
        const auto bytes = fs::file_size(path);
        if (bytes % 16 != 0) {
            throw std::runtime_error("Polyglot book has an incomplete 16-byte entry");
        }
        count_ = bytes / 16;
    }

    [[nodiscard]] std::uint64_t count() const noexcept { return count_; }

    std::vector<Entry> find(const Board& board, std::uint64_t hash)
    {
        std::uint64_t low = 0;
        auto high = count_;
        while (low < high) {
            const auto center = low + (high - low) / 2;
            if (big_endian<8>(read(center), 0) < hash) {
                low = center + 1;
            } else {
                high = center;
            }
        }
        std::vector<Entry> entries;
        for (auto i = low; i < count_; ++i) {
            const auto record = read(i);
            if (big_endian<8>(record, 0) != hash) {
                break;
            }
            const auto move = decode_move(board, static_cast<std::uint16_t>(big_endian<2>(record, 8)));
            if (move != Move::NO_MOVE && board.isLegal(move)) {
                entries.push_back({move, static_cast<std::uint16_t>(big_endian<2>(record, 10)),
                    static_cast<std::uint32_t>(big_endian<4>(record, 12))});
            }
        }
        std::ranges::stable_sort(entries, std::greater{}, &Entry::weight);
        return entries;
    }

private:
    std::array<unsigned char, 16> read(std::uint64_t index)
    {
        std::array<unsigned char, 16> entry;
        file_.seekg(static_cast<std::streamoff>(index * entry.size()));
        if (!file_.read(reinterpret_cast<char*>(entry.data()), static_cast<std::streamsize>(entry.size()))) {
            throw std::runtime_error("could not read a Polyglot entry");
        }
        return entry;
    }

    std::ifstream file_;
    std::uint64_t count_ = 0;
};

class Survey {
public:
    Survey(Book& book, std::ostream& output, std::stop_token stop) : book_(book), output_(output), stop_(stop) {}

    void write(const Board& board, std::uint64_t key, unsigned remaining)
    {
        if (stop_.stop_requested()) {
            throw std::runtime_error("survey export cancelled");
        }
        if (remaining == 0 || std::ranges::find(path_, key) != path_.end()) {
            return;
        }
        const auto entries = book_.find(board, key);
        if (entries.empty()) {
            return;
        }
        path_.push_back(key);
        move_text(board, entries.front());
        for (const auto& alternate : std::span(entries).subspan(1)) {
            output_ << "( ";
            move_text(board, alternate);
            continuation(board, alternate, remaining - 1);
            output_ << ") ";
        }
        continuation(board, entries.front(), remaining - 1);
        path_.pop_back();
    }

    [[nodiscard]] std::uint64_t moves() const noexcept { return moves_; }

private:
    void move_text(const Board& board, const Entry& entry)
    {
        if (++moves_ > 100'000) {
            throw std::runtime_error("survey exceeds 100,000 moves; choose a smaller depth or a narrower starting position");
        }
        output_ << board.fullMoveNumber() << (board.sideToMove() == Color::WHITE ? ". " : "... ")
                << uci::moveToSan(board, entry.move) << " {Weight " << entry.weight << "} ";
        if (moves_ % 8 == 0) {
            output_.put('\n');
        }
    }

    void continuation(Board board, const Entry& entry, unsigned remaining)
    {
        if (remaining != 0) {
            board.makeMove<false>(entry.move);
            write(board, board.hash(), remaining);
        }
    }

    Book& book_;
    std::ostream& output_;
    std::stop_token stop_;
    std::vector<std::uint64_t> path_;
    std::uint64_t moves_ = 0;
};

}

std::expected<BookPosition, std::string> polyglot_moves(const fs::path& book, std::string_view fen)
{
    try {
        const auto position = starting_position(fen);
        Book source(book);
        const auto entries = source.find(position.board, position.hash);
        BookPosition result{position.fen, source.count(), {}};
        for (const auto& entry : entries) {
            auto next = position.board;
            next.makeMove<false>(entry.move);
            result.moves.push_back({uci::moveToSan(position.board, entry.move), next.getFen(), entry.weight, entry.learn});
        }
        return result;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<std::uint64_t, std::string> export_polyglot_survey(
    const fs::path& book, std::string_view fen, const fs::path& output, unsigned max_plies, std::stop_token stop)
{
    bool created = false;
    try {
        if (max_plies == 0 || max_plies > 40) {
            throw std::runtime_error("choose a survey depth between 1 and 40 plies");
        }
        const auto position = starting_position(fen);
        Book source(book);
        std::ofstream file(output, std::ios::binary | std::ios::noreplace);
        if (!file) {
            throw std::runtime_error("cannot create the survey PGN; check whether the file already exists");
        }
        created = true;
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file << "[Event \"Opening Book Survey\"]\n[Site \"?\"]\n[Date \"????.??.??\"]\n"
             << "[Round \"?\"]\n[White \"?\"]\n[Black \"?\"]\n[Result \"*\"]\n";
        if (position.fen != Board().getFen()) {
            file << "[SetUp \"1\"]\n[FEN \"" << position.fen << "\"]\n";
        }
        file.put('\n');
        Survey survey(source, file, stop);
        survey.write(position.board, position.hash, max_plies);
        if (survey.moves() == 0) {
            throw std::runtime_error("the book has no legal moves from this position");
        }
        file << "*\n";
        file.close();
        return survey.moves();
    } catch (const std::exception& error) {
        if (created) {
            std::error_code ignored;
            fs::remove(output, ignored);
        }
        return std::unexpected(error.what());
    }
}

}
