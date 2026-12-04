#include <chesscore/database.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <array>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>

namespace {

namespace fs = std::filesystem;

struct Area {
    fs::path path = fs::current_path() / ("ocdb-test-" + std::to_string(std::random_device{}()));

    Area() { REQUIRE(fs::create_directory(path)); }
    ~Area() { std::error_code error; fs::remove_all(path, error); }
};

std::string contents(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

}

TEST_CASE("PGN reimport preserves indexed binary game data")
{
    Area area;
    std::istringstream source(R"PGN(% ignored PGN escape line
[Event "Café \"Open\""]
[Custom_Tag "Retained"]
[Result "*"]

1.e4! {[%cal Ge2e4] [%csl Re4]} (1.d4$2 d5 (1...Nf6) (1...Z0 (1...e6) 2.c4) 2.c4) e5 ; a line comment
2.Nf3 * {after the result}

[Event "Chess960 castling"]
[Variant "Chess960"]
[SetUp "1"]
[FEN "4k3/8/8/8/8/8/8/RK5R w HA - 0 1"]

1.O-O (1.O-O-O) *

[FEN "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1"]

1.exd6 *

[FEN "4k3/P7/8/8/8/8/8/4K3 w - - 0 1"]

1.a8=N *
)PGN");
    const auto database = area.path / "first.ocdb";
    const auto written = chesscore::import_pgn(source, database);
    INFO((written ? "" : written.error()));
    REQUIRE(written == 4);
    REQUIRE(fs::file_size(database / "games.idx") == 64);

    std::ostringstream pgn;
    const auto exported = chesscore::export_pgn(database, pgn);
    INFO((exported ? "" : exported.error()));
    REQUIRE(exported == 4);
    const auto text = pgn.str();
    REQUIRE(text.find("$1 {") != std::string::npos);
    REQUIRE(text.find("$2") != std::string::npos);
    REQUIRE(text.find("[%cal Ge2e4] [%csl Re4]") != std::string::npos);
    REQUIRE(text.find("* {after the result}") != std::string::npos);
    REQUIRE(text.find("a8=N") != std::string::npos);
    REQUIRE(text.find("Z0") != std::string::npos);

    std::istringstream roundtrip(text);
    const auto reopened = area.path / "second.ocdb";
    REQUIRE(chesscore::import_pgn(roundtrip, reopened) == 4);
    for (const auto* file : {"header.bin", "games.idx", "moves.dat"}) {
        REQUIRE(contents(database / file) == contents(reopened / file));
    }
}

TEST_CASE("Failed or cancelled imports leave the destination unpublished")
{
    Area area;
    const auto destination = area.path / "new.ocdb";
    SECTION("A legal game followed by an illegal game") {
        std::istringstream bad("[Event \"ok\"]\n1.e4 *\n[Event \"bad\"]\n1.e5 *");
        const auto result = chesscore::import_pgn(bad, destination);
        REQUIRE_FALSE(result);
        REQUIRE(result.error().find("game 2") != std::string::npos);
    }
    SECTION("A truncated game") {
        std::istringstream bad("1.e4 (1.d4)");
        REQUIRE_FALSE(chesscore::import_pgn(bad, destination));
    }
    SECTION("A cancellation request") {
        std::istringstream valid("1.e4 *");
        std::stop_source stop;
        stop.request_stop();
        REQUIRE_FALSE(chesscore::import_pgn(valid, destination, chesscore::PgnEncoding::utf8, stop.get_token()));
    }
    REQUIRE_FALSE(fs::exists(destination));
    REQUIRE_FALSE(fs::exists(area.path / "new.ocdb.importing"));
}

TEST_CASE("Legacy encoding is converted without overwriting an existing database")
{
    Area area;
    const auto database = area.path / "new.ocdb";
    std::istringstream latin1("[Event \"Caf\xe9\"]\n1.e4 *");
    REQUIRE(chesscore::import_pgn(latin1, database, chesscore::PgnEncoding::latin1) == 1);
    const auto before = contents(database / "moves.dat");
    std::istringstream replacement("1.d4 *");
    REQUIRE_FALSE(chesscore::import_pgn(replacement, database));
    REQUIRE(contents(database / "moves.dat") == before);
    std::ostringstream normalized;
    REQUIRE(chesscore::export_pgn(database, normalized) == 1);
    REQUIRE(normalized.str().find("Café") != std::string::npos);

    fs::resize_file(database / "moves.dat", before.size() - 1);
    REQUIRE_FALSE(chesscore::export_pgn(database, normalized));
}

TEST_CASE("Mixed encoding preserves valid UTF-8 and converts isolated Windows-1252 bytes")
{
    Area area;
    const auto database = area.path / "mixed.ocdb";
    const std::string text = "\xef\xbb\xbf[Event \"Café " "\x97" " Finale\"]\n1.e4 *";
    std::istringstream strict(text);
    REQUIRE_FALSE(chesscore::import_pgn(strict, database));
    std::istringstream mixed(text);
    REQUIRE(chesscore::import_pgn(mixed, database, chesscore::PgnEncoding::mixed_utf8_windows1252) == 1);
    std::ostringstream normalized;
    REQUIRE(chesscore::export_pgn(database, normalized) == 1);
    REQUIRE(normalized.str().find("Café — Finale") != std::string::npos);
}

TEST_CASE("Clipbase snapshots preserve import order and support paged headers")
{
    Area area;
    const auto first = area.path / "first.ocdb";
    const auto second = area.path / "second.ocdb";
    std::ostringstream corpus;
    for (unsigned i = 0; i < 600; ++i) {
        corpus << "[White \"Player " << i << "\"]\n1.e4 e5 *\n\n";
    }
    std::istringstream pgn(corpus.str());
    std::vector<chesscore::ImportProgress> progress;
    REQUIRE(chesscore::import_pgn(pgn, first, chesscore::PgnEncoding::utf8, {},
        [&](chesscore::ImportProgress value) { progress.push_back(value); }) == 600);
    REQUIRE(progress.size() > 1);
    REQUIRE(progress.back().games == 600);
    REQUIRE(progress.back().bytes == corpus.str().size());
    REQUIRE(progress.front().games < progress.back().games);

    std::istringstream later("[White \"Last player\"]\n1.d4 *\n");
    REQUIRE(chesscore::import_pgn(later, second) == 1);
    const std::array sources{first, second};
    const auto saved = area.path / "saved.ocdb";
    REQUIRE(chesscore::save_databases(sources, saved) == 601);
    const auto page = chesscore::game_headers(saved, 599, 200);
    REQUIRE(page);
    REQUIRE(page->size() == 2);
    REQUIRE(page->at(0).white == "Player 599");
    REQUIRE(page->at(1).white == "Last player");
    const auto exportPath = area.path / "saved.pgn";
    REQUIRE(chesscore::export_databases(sources, exportPath) == 601);
    REQUIRE_FALSE(chesscore::export_databases(sources, exportPath));
}
