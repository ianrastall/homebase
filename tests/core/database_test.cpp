#include <chesscore/database.hpp>
#include <chesscore/game_table.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <future>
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

TEST_CASE("PGN tokens and quoted text survive input buffer boundaries")
{
    Area area;
    // The importer reads 1 MiB blocks.
    constexpr std::size_t block = 1024 * 1024;
    const auto database = area.path / "boundary.ocdb";
    std::string pgn = "[Event \"";
    pgn.resize(block - 1, 'x');
    pgn += "\\\"quoted\\\"\"]\n1. ";
    pgn.resize(2 * block - 1, ' ');
    pgn += "e4 *\n";
    std::istringstream source(std::move(pgn));
    REQUIRE(chesscore::import_pgn(source, database) == 1);
    std::ostringstream exported;
    REQUIRE(chesscore::export_pgn(database, exported) == 1);
    CHECK(exported.str().find("\\\"quoted\\\"\"]") != std::string::npos);
    CHECK(exported.str().find("1. e4 *") != std::string::npos);
}

TEST_CASE("Parallel import finds every game boundary that sequential reading would")
{
    Area area;
    // Each pattern hides text that looks like a game boundary where the reader must not split.
    const std::array<std::string, 9> patterns{
        "[White \"@\"]\n[Event \"{ ; \\\" \\\\ 1-0 [\"]\n\n1.e4 e5 2.Nf3 1-0\n\n",
        "[White \"@\"]\n{ between tags\n[Event \"fake\"]\n1.e4 *\n}\n[Black \"x\"]\n\n1.d4 *\n\n",
        "[White \"@\"]\n\n1.e4 (1.d4 d5) e5 1/2-1/2 {after [White \"fake\"] 1-0} ; line [White \"fake\"] *\n",
        "[White \"@\"]\n%[White \"escaped\"] 1-0\n1.c4 $1*\n",
        "1.d4 d5 0-1\n",
        "[White \"@\"]\r\r1.Nf3 *\r",
        "[White \"@\"] 1.e4 0-1 ",
        "[White \"@\"]\n1.e4 { unclosed in a comment ( } e5 $14 0-1\n\n",
        "[White \"@\"]\n[Annotator \"a\\\\\"]\n1.e4 1-0\n"};
    std::string corpus;
    std::vector<std::string> whites;
    std::minstd_rand random(42);
    // Exceed the importer's 1 MiB read block so that patterns also straddle reads.
    while (corpus.size() < 1280 * 1024) {
        for (const auto& pattern : patterns) {
            auto game = pattern;
            std::string name;
            if (const auto marker = game.find('@'); marker != std::string::npos) {
                name = "G" + std::to_string(whites.size());
                game.replace(marker, 1, name);
            }
            corpus += game;
            whites.push_back(name);
            // Batches hold 256 games. Add a random number of plain games so that batch cuts land everywhere in the patterns.
            for (auto filler = random() % 7; filler != 0; --filler) {
                whites.push_back("G" + std::to_string(whites.size()));
                corpus += "[White \"" + whites.back() + "\"]\n1.e4 *\n\n";
            }
        }
    }
    std::istringstream source(corpus);
    const auto database = area.path / "patterns.ocdb";
    const auto imported = chesscore::import_pgn(source, database);
    INFO((imported ? "" : imported.error()));
    REQUIRE(imported == whites.size());

    const std::array sources{chesscore::open_game_source(database).value()};
    const auto columns = chesscore::game_columns();
    const auto white = static_cast<std::size_t>(std::ranges::find(columns, "White", &chesscore::GameColumn::tag) - columns.begin());
    const auto page = chesscore::game_table_page(sources, 0, static_cast<std::uint32_t>(whites.size()));
    REQUIRE(page);
    REQUIRE(page->size() == whites.size());
    for (std::size_t i = 0; i < whites.size(); ++i) {
        INFO(i);
        REQUIRE(page->at(i).at(white) == whites[i]);
    }
}

TEST_CASE("Parallel import reports the earliest failing game")
{
    Area area;
    std::string corpus;
    for (unsigned i = 1; i <= 700; ++i) {
        corpus += "[White \"" + std::to_string(i) + "\"]\n";
        corpus += i == 10 ? "1.e5 *\n\n" : i == 600 ? "1.e4 {unterminated\n\n" : "1.e4 *\n\n";
    }
    std::istringstream source(corpus);
    const auto result = chesscore::import_pgn(source, area.path / "errors.ocdb");
    REQUIRE_FALSE(result);
    INFO(result.error());
    REQUIRE(result.error().find("game 10:") != std::string::npos);

    // A percent sign after a result is not an escape line, even where a new batch of games begins.
    std::string escape;
    for (unsigned i = 1; i <= 300; ++i) {
        escape += i == 257 ? "%x\n1.e4 *\n" : "[White \"" + std::to_string(i) + "\"]\n1.e4 * ";
    }
    std::istringstream stray(escape);
    REQUIRE_FALSE(chesscore::import_pgn(stray, area.path / "escape.ocdb"));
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

    // Export formats batches in parallel but must write them in source order.
    const auto text = contents(exportPath);
    std::size_t previous = 0;
    for (const auto* white : {"\"Player 0\"", "\"Player 255\"", "\"Player 256\"", "\"Player 599\"", "\"Last player\""}) {
        const auto found = text.find(white);
        REQUIRE(found != std::string::npos);
        REQUIRE(found >= previous);
        previous = found;
    }
    std::istringstream reimport(text);
    REQUIRE(chesscore::import_pgn(reimport, area.path / "reimported.ocdb") == 601);

    std::stop_source stop;
    stop.request_stop();
    std::ostringstream cancelled;
    REQUIRE_FALSE(chesscore::export_pgn(first, cancelled, stop.get_token()));
}

TEST_CASE("Game columns sort every imported batch and keep equal and missing values stable")
{
    Area area;
    const auto first = area.path / "one.ocdb";
    const auto second = area.path / "two.ocdb";
    std::ostringstream pgn;
    for (unsigned i = 0; i < 201; ++i) {
        pgn << "[White \"Low " << i << "\"]\n[WhiteElo \"999\"]\n[Round \"2.9\"]\n*\n\n";
    }
    std::istringstream old(pgn.str());
    REQUIRE(chesscore::import_pgn(old, first) == 201);
    std::istringstream recent(R"PGN([White "High"]
[WhiteElo "2400"]
[Round "10.1"]
[ECO "C20"]
[Opening "King's Pawn"]
[Variation "Bishop's Opening"]

1.e4 (1.d4 d5) e5 2.Bc4 *

[White "Middle"]
[WhiteElo "1600"]
[Round "2.10"]
[PlyCount "12"]

*

[White "Unrated"]
[WhiteElo "?"]
[Round "?"]
[Board "7"]
[Variant "Chess960"]
[SetUp "1"]
[FEN "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w HAha - 0 1"]

*

[White "Number zero"]
[Variant "Fischer Random"]
[FEN "bbqnnrkr/pppppppp/8/8/8/8/PPPPPPPP/BBQNNRKR w HFhf - 0 1"]

*
)PGN");
    REQUIRE(chesscore::import_pgn(recent, second) == 4);
    const std::array sources{chesscore::open_game_source(first).value(), chesscore::open_game_source(second).value()};
    const auto column = [](std::string_view name) {
        const auto columns = chesscore::game_columns();
        const auto found = std::ranges::find(columns, name, &chesscore::GameColumn::tag);
        REQUIRE(found != columns.end());
        return static_cast<std::size_t>(found - columns.begin());
    };
    const auto round = chesscore::sort_games(sources, column("Round"));
    REQUIRE(round);
    REQUIRE(round->ordinal(200, false) == 200);
    REQUIRE(round->ordinal(201, false) == 202);
    REQUIRE(round->ordinal(202, false) == 201);
    REQUIRE(round->ordinal(203, false) == 203);
    REQUIRE(round->ordinal(203, true) == 203);
    REQUIRE(round->ordinal(0, true) == 201);
    REQUIRE(round->ordinal(2, true) == 0);
    REQUIRE(round->ordinal(202, true) == 200);
    const auto elo = chesscore::sort_games(sources, column("WhiteElo"));
    REQUIRE(elo);
    const auto page = chesscore::game_table_page(sources, 0, 2, &*elo, true);
    REQUIRE(page);
    REQUIRE(page->size() == 2);
    CHECK(page->at(0).at(column("White")) == "High");
    CHECK(page->at(0).at(column("ECO")) == "C20");
    CHECK(page->at(0).at(column("Opening")) == "King's Pawn");
    CHECK(page->at(0).at(column("Variation")) == "Bishop's Opening");
    CHECK(page->at(0).at(column("PlyCount")) == "3");
    CHECK(page->at(1).at(column("PlyCount")) == "12");
    const auto lastPage = chesscore::game_table_page(sources, 203, 200, &*elo, true);
    REQUIRE(lastPage);
    REQUIRE(lastPage->size() == 2);
    CHECK(lastPage->at(0).at(column("WhiteElo")).empty());
    CHECK(lastPage->at(0).at(column("Board")) == "7");
    CHECK(lastPage->at(0).at(column("@Chess960")) == "518");
    CHECK(lastPage->at(1).at(column("@Chess960")) == "0");
    const auto frc = chesscore::sort_games(sources, column("@Chess960"));
    REQUIRE(frc);
    CHECK(frc->ordinal(0, false) == 204);
    CHECK(frc->ordinal(0, true) == 203);
    CHECK(frc->ordinal(2, true) == 0);

    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(chesscore::sort_games(sources, column("Round"), stop.get_token()));
}

TEST_CASE("Quick filters compose across sources and keep game ordering and paging")
{
    Area area;
    const auto first = area.path / "first.ocdb";
    const auto second = area.path / "second.ocdb";
    std::istringstream pgn(R"PGN([Event "City Open"]
[Date "2024.??.??"]
[White "Iván Example"]
[WhiteElo "900"]
*

[Event "Club Open"]
[Date "2024.01.02"]
[White "Iván Example"]
*

[Event "City Open"]
[Date "????.??.??"]
[Black "Iván Example"]
*
)PGN");
    REQUIRE(chesscore::import_pgn(pgn, first) == 3);
    std::istringstream later(R"PGN([Event "City Open"]
[Date "2024.02.01"]
[White "Player Two"]
[Black "Iván Example"]
[WhiteElo "2300"]
*
)PGN");
    REQUIRE(chesscore::import_pgn(later, second) == 1);

    const std::array sources{chesscore::open_game_source(first).value(), chesscore::open_game_source(second).value()};
    const auto selection = chesscore::filter_games(sources, {"example", "CITY", "2024"});
    REQUIRE(selection);
    CHECK(*selection == chesscore::GameSelection{0, 3});
#ifdef _WIN32
    const auto unicode = chesscore::filter_games(sources, {"IVÁN", {}, {}});
    REQUIRE(unicode);
    CHECK(*unicode == chesscore::GameSelection{0, 1, 2, 3});
#endif
    const auto columns = chesscore::game_columns();
    const auto elo = std::ranges::find(columns, "WhiteElo", &chesscore::GameColumn::tag);
    REQUIRE(elo != columns.end());
    const auto order = chesscore::sort_games(sources, static_cast<std::size_t>(elo - columns.begin()), {}, {}, &*selection);
    REQUIRE(order);
    const auto page = chesscore::game_table_page(sources, 0, 1, &*order, true, {}, &*selection);
    REQUIRE(page);
    REQUIRE(page->size() == 1);
    CHECK(page->front().front() == "Player Two");
    const auto next = chesscore::game_table_page(sources, 1, 1, &*order, true, {}, &*selection);
    REQUIRE(next);
    REQUIRE(next->size() == 1);
    CHECK(next->front().front() == "Iván Example");

    const auto empty = chesscore::filter_games(sources, {{}, {}, "2022"});
    REQUIRE(empty);
    CHECK(empty->empty());
    CHECK_FALSE(chesscore::filter_games(sources, {{}, {}, "202"}));
    std::stop_source stop;
    CHECK_FALSE(chesscore::filter_games(sources, {"example", {}, {}}, stop.get_token(),
        [&](std::uint64_t scanned, std::uint64_t total) { if (scanned == total) stop.request_stop(); }));
}

TEST_CASE("File export publishes only complete output and preserves an existing file")
{
    Area area;
    const auto first = area.path / "first.ocdb";
    const auto second = area.path / "second.ocdb";
    std::istringstream pgn("[White \"First\"]\n1.e4 *\n");
    std::istringstream later("[White \"Second\"]\n1.d4 *\n");
    REQUIRE(chesscore::import_pgn(pgn, first) == 1);
    REQUIRE(chesscore::import_pgn(later, second) == 1);
    const auto destination = area.path / "export.pgn";
    const std::array missing{first, area.path / "missing.ocdb"};
    CHECK_FALSE(chesscore::export_databases(missing, destination));
    CHECK_FALSE(fs::exists(destination));

    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(chesscore::export_databases(std::span(&first, 1), destination, stop.get_token()));
    CHECK_FALSE(fs::exists(destination));

    auto concurrent = std::async(std::launch::async, [&] { return chesscore::export_databases(std::span(&first, 1), destination); });
    const auto other = chesscore::export_databases(std::span(&second, 1), destination);
    const auto result = concurrent.get();
    REQUIRE(result.has_value() != other.has_value());
    CHECK(contents(destination).contains(result ? "First" : "Second"));
    for (const auto& entry : fs::directory_iterator(area.path)) {
        CHECK_FALSE(entry.path().filename().string().starts_with(".homebase-export-"));
    }
}
