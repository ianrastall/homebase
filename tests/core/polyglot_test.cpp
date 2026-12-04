#include <chesscore/database.hpp>
#include <chesscore/polyglot.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <fstream>
#include <random>

namespace {

void book_entry(std::ostream& output, std::uint64_t key, std::uint16_t move, std::uint16_t weight)
{
    for (int shift = 56; shift >= 0; shift -= 8) {
        output.put(static_cast<char>(key >> shift));
    }
    output.put(static_cast<char>(move >> 8));
    output.put(static_cast<char>(move));
    output.put(static_cast<char>(weight >> 8));
    output.put(static_cast<char>(weight));
    output.write("\0\0\0\0", 4);
}

}

TEST_CASE("Polyglot opens a standard book and writes a replayable PGN survey")
{
    namespace fs = std::filesystem;
    const auto dir = fs::current_path() / ("book-test-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ignored; fs::remove_all(dir, ignored); }
    } cleanup{dir};
    const auto book = dir / "moves.bin";
    std::ofstream records(book, std::ios::binary);
    REQUIRE(records);
    constexpr std::uint64_t initial = 0x463b96181691fc9c;
    constexpr std::uint64_t afterE4 = 0x823c9b50fd114196;
    book_entry(records, initial, (11 << 6) | 27, 10);
    book_entry(records, initial, (12 << 6) | 28, 30);
    book_entry(records, afterE4, (52 << 6) | 36, 20);
    records.close();

    const auto root = chesscore::polyglot_moves(book, {});
    REQUIRE(root);
    REQUIRE(root->entries == 3);
    REQUIRE(root->moves.size() == 2);
    REQUIRE(root->moves[0].san == "e4");
    REQUIRE(root->moves[0].weight == 30);
    const auto replies = chesscore::polyglot_moves(book, root->moves[0].next_fen);
    REQUIRE(replies);
    REQUIRE(replies->moves.size() == 1);
    REQUIRE(replies->moves[0].san == "e5");

    const auto survey = dir / "survey.pgn";
    REQUIRE(chesscore::export_polyglot_survey(book, {}, survey, 2) == 3);
    std::ifstream pgn(survey, std::ios::binary);
    REQUIRE(chesscore::import_pgn(pgn, dir / "survey.ocdb") == 1);
    REQUIRE_FALSE(chesscore::export_polyglot_survey(book, {}, survey, 2));
    fs::resize_file(book, 47);
    REQUIRE_FALSE(chesscore::polyglot_moves(book, {}));
}
