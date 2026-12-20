#include <chesscore/crosstable.hpp>
#include <chesscore/game_catalog.hpp>
#include <chesscore/game_editor.hpp>
#include <chesscore/game_preview.hpp>
#include <chesscore/opening_tree.hpp>
#include <chesscore/player_names.hpp>
#include <chesscore/rating_pool.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <random>
#include <sstream>

namespace {

namespace fs = std::filesystem;

struct Fixture {
    fs::path path = fs::current_path() / ("ocdb-browser-" + std::to_string(std::random_device{}()));

    Fixture() { REQUIRE(fs::create_directory(path)); }
    ~Fixture() { std::error_code ignored; fs::remove_all(path, ignored); }

    chesscore::GameSource import(const char* name, std::string text, std::uint64_t expected) const
    {
        const auto target = path / name;
        std::istringstream pgn(std::move(text));
        const auto imported = chesscore::import_pgn(pgn, target);
        INFO((imported ? "" : imported.error()));
        REQUIRE(imported == expected);
        return chesscore::open_game_source(target).value();
    }
};

}

TEST_CASE("Database summaries preserve game counts, ratings, colors and tournament editions across batches")
{
    Fixture fixture;
    const auto first = fixture.import("one.ocdb", R"PGN([Event "City Open"]
[Site "Boston"]
[EventDate "2024.05.01"]
[Date "2024.05.02"]
[Round "01.2"]
[White "Iván"]
[Black "Other"]
[WhiteElo "2200"]
1.e4 1-0

[Event "City Open"]
[Site "Chicago"]
[EventDate "2024.05.01"]
[Date "2024.05.03"]
[Round "1"]
[White "Iván Junior"]
[Black "Other"]
1.e4 0-1

[Event "?"]
[White "Iván"]
[Black "Iván"]
[BlackElo "2340"]
*
)PGN", 3);
    const auto second = fixture.import("two.ocdb", R"PGN([Event "City Open"]
[Site "Boston"]
[EventDate "2024.05.01"]
[Date "2024.05.05"]
[Round "1.9"]
[White "Other"]
[Black "Iván"]
[BlackElo "2100"]
1.d4 1/2-1/2

[Event "City Open"]
[Site "Boston"]
[EventDate "2023.05.01"]
[Date "2023.05.04"]
[Round "2"]
[White "?"]
[Black "Other"]
1.d4 *
)PGN", 2);
    const std::array sources{first, second};
    const auto catalog = chesscore::build_game_catalog(sources);
    REQUIRE(catalog);
    REQUIRE(catalog->players.size() == 3);
    const auto player = std::ranges::find(catalog->players, "Iván", &chesscore::PlayerSummary::name);
    REQUIRE(player != catalog->players.end());
    CHECK(player->games == 3);
    CHECK(player->white.wins == 1);
    CHECK(player->white.unfinished == 1);
    CHECK(player->black.draws == 1);
    CHECK(player->black.unfinished == 1);
    CHECK(player->minimum_elo == 2100);
    CHECK(player->maximum_elo == 2340);
    CHECK(player->dates.first == 20240502);
    CHECK(player->dates.last == 20240505);

    REQUIRE(catalog->tournaments.size() == 3);
    const auto& mostRecent = catalog->tournaments.front();
    CHECK(mostRecent.key.site == "Boston");
    CHECK(mostRecent.key.edition == 20240501);
    CHECK(mostRecent.games == 2);
    CHECK(mostRecent.rounds == 1);
    CHECK(mostRecent.dates.last == 20240505);
    const auto found = chesscore::find_catalog_rows(*catalog, chesscore::CatalogSection::tournaments, "bOSTON");
    CHECK(found == std::vector<std::size_t>{0, 2});
    CHECK(chesscore::filter_games(sources, {{}, {}, {}, std::string("Iván")}) == chesscore::GameSelection{0, 2, 3});
    const auto selection = chesscore::filter_games(sources, {{}, {}, {}, mostRecent.key});
    REQUIRE(selection == chesscore::GameSelection{0, 3});
    const auto order = chesscore::sort_games(sources, 0, {}, {}, &*selection);
    REQUIRE(order);
    std::vector<chesscore::GameReference> references;
    const auto page = chesscore::game_table_page(sources, 0, 2, &*order, true, {}, &*selection, &references);
    REQUIRE(page);
    REQUIRE(references.size() == 2);
    CHECK(references.front().source == 1);
    CHECK(references.front().game == 0);
    CHECK(references.back().source == 0);
    CHECK(references.back().game == 0);
    const auto preview = chesscore::read_game_preview(sources[references.front().source], references.front().game);
    REQUIRE(preview);
    CHECK(preview->headers.white == "Other");
    CHECK(preview->positions.back().san == "d4");

    std::stop_source stop;
    CHECK_FALSE(chesscore::build_game_catalog(sources, stop.get_token(),
        [&](auto scanned, auto total) { if (scanned == total) stop.request_stop(); }));
}

TEST_CASE("Game previews replay their main line from standard, custom and Chess960 positions")
{
    Fixture fixture;
    const auto source = fixture.import("preview.ocdb", R"PGN([White "White player"]
[Black "Black player"]
1.e4 {central pawn} (1.d4 (1.c4 e5) d5) e5 2.Nf3 *

[SetUp "1"]
[FEN "7k/8/8/8/8/8/1pK5/8 b - - 0 42"]
42... b1=Q+ *

[Variant "Chess960"]
[SetUp "1"]
[FEN "r3k2r/8/8/8/8/8/8/R3K2R w HAha - 0 1"]
1.O-O *
)PGN", 3);
    const auto mainline = chesscore::read_game_preview(source, 0);
    REQUIRE(mainline);
    REQUIRE(mainline->positions.size() == 4);
    CHECK(mainline->positions.front().pieces[12] == 'P');
    CHECK(mainline->positions[1].pieces[28] == 'P');
    CHECK(mainline->positions[1].pieces[27] == '.');
    CHECK(mainline->positions[1].from == 12);
    CHECK(mainline->positions[1].to == 28);
    CHECK(mainline->positions[1].white_to_move == false);
    CHECK(mainline->positions[2].san == "e5");
    CHECK(mainline->positions[3].move_number == 2);

    const auto setup = chesscore::read_game_preview(source, 1);
    REQUIRE(setup);
    REQUIRE(setup->positions.size() == 2);
    CHECK(setup->positions.front().white_to_move == false);
    CHECK(setup->positions.back().move_number == 42);
    CHECK(setup->positions.back().pieces[1] == 'q');
    CHECK(setup->positions.back().san == "b1=Q+");

    const auto castled = chesscore::read_game_preview(source, 2);
    REQUIRE(castled);
    REQUIRE(castled->positions.size() == 2);
    CHECK(castled->positions.back().to == 6);
    CHECK(castled->positions.back().pieces[6] == 'K');
    CHECK(castled->positions.back().pieces[5] == 'R');
    CHECK_FALSE(chesscore::read_game_preview(source, 3));

    const auto e4 = chesscore::play_board_move(mainline->positions.front().fen, false, 12, 28);
    REQUIRE(e4);
    CHECK(e4->fen == mainline->positions[1].fen);
    CHECK_FALSE(chesscore::play_board_move(mainline->positions.front().fen, false, 12, 36));
    const auto prompt = chesscore::play_board_move(setup->positions.front().fen, false, 9, 1);
    REQUIRE_FALSE(prompt);
    CHECK(prompt.error() == chesscore::BoardMoveError::promotion_required);
    const auto underpromotion = chesscore::play_board_move(setup->positions.front().fen, false, 9, 1, 'n');
    REQUIRE(underpromotion);
    CHECK(underpromotion->pieces[1] == 'n');
    const auto castle = chesscore::play_board_move(castled->positions.front().fen, true, 4, 6);
    REQUIRE(castle);
    CHECK(castle->fen == castled->positions.back().fen);
}

TEST_CASE("Board edits publish one game and appear in previews, tables, copies and PGN exports")
{
    using Kind = chesscore::MoveAnnotation::Kind;
    Fixture fixture;
    const auto source = fixture.import("edit.ocdb", R"PGN([Event "Variations"]
[PlyCount "3"]
[White "White player"]
[Black "Black player"]
{start} 1.e4 $1 {main} ({queen pawn} 1.d4 (1.c4 e5) d5 (1...Nf6 $10 {Indian})) e5 2.Nf3 * {after result}

[Event "Other game"]
1.Nf3 *
)PGN", 2);
    const auto loaded = chesscore::open_game_editor(source, 0);
    const auto stale = chesscore::open_game_editor(source, 0);
    REQUIRE(loaded);
    REQUIRE(stale);
    auto& editor = **loaded;
    const auto roots = editor.node(0).children;
    REQUIRE(roots.size() == 3);
    CHECK(editor.node(0).after.front().text == "start");
    CHECK(editor.node(roots[0]).after.front().nag == 1);
    CHECK(editor.node(roots[1]).before.front().text == "queen pawn");
    CHECK(editor.node(roots[2]).position.san == "c4");
    const auto replies = editor.node(roots[1]).children;
    REQUIRE(replies.size() == 2);
    CHECK(editor.node(replies[1]).position.san == "Nf6");
    editor.set_annotations(replies[1], {}, {{Kind::comment, "Flexible entry"}, {Kind::nag, {}, 14}});
    const auto move = editor.prepare_move(replies[1], 10, 26, '\0');
    REQUIRE(move);
    CHECK_FALSE(move->existing);
    editor.insert_move(move->node, 0);
    CHECK(editor.prepare_move(replies[1], 10, 26, '\0')->existing);
    editor.reorder_move(roots[1], 0);
    editor.reorder_move(replies[1], 0);
    editor.remove_move(move->node);

    std::stop_source cancelled;
    cancelled.request_stop();
    CHECK_FALSE(editor.save(cancelled.get_token()));
    CHECK(chesscore::read_game_preview(source, 0)->positions[1].san == "e4");
    REQUIRE(editor.save());
    (*stale)->set_annotations(0, {}, {{Kind::comment, "Overwritten"}});
    const auto conflict = (*stale)->save();
    REQUIRE_FALSE(conflict);
    CHECK(conflict.error().contains("changed on disk"));

    const auto preview = chesscore::read_game_preview(source, 0);
    REQUIRE(preview);
    REQUIRE(preview->positions.size() == 3);
    CHECK(preview->positions[1].san == "d4");
    CHECK(preview->positions[2].san == "Nf6");
    const auto table = chesscore::game_table_page(std::span(&source, 1), 0, 2);
    REQUIRE(table);
    const auto columns = chesscore::game_columns();
    const auto ply = static_cast<std::size_t>(std::ranges::find(columns, "PlyCount", &chesscore::GameColumn::tag) - columns.begin());
    CHECK(table->at(0).at(ply) == "2");
    CHECK(chesscore::read_game_preview(source, 1)->positions[1].san == "Nf3");

    std::ostringstream exported;
    REQUIRE(chesscore::export_pgn(source.path, exported) == 2);
    const auto pgn = exported.str();
    CHECK(pgn.contains("{start}"));
    CHECK(pgn.contains("d4 {queen pawn}"));
    CHECK(pgn.contains("Nf6 {Flexible entry} $14"));
    CHECK(pgn.contains("e4 $1 {main}"));
    CHECK(pgn.contains("* {after result}"));
    CHECK_FALSE(pgn.contains("Overwritten"));
    const auto imported = fixture.import("roundtrip.ocdb", pgn, 2);
    const auto reopened = chesscore::open_game_editor(imported, 0);
    REQUIRE(reopened);
    CHECK((*reopened)->node(0).children.size() == 3);
    const auto copy = fixture.path / "copy.ocdb";
    REQUIRE(chesscore::save_databases(std::span(&source.path, 1), copy) == 2);
    std::ostringstream copied;
    REQUIRE(chesscore::export_pgn(copy, copied) == 2);
    CHECK(copied.str() == pgn);

    // Saving again replaces the edited record, including resurrection of an undone line.
    editor.insert_move(move->node, 0);
    REQUIRE(editor.save());
    const auto latest = chesscore::read_game_preview(source, 0);
    REQUIRE(latest);
    REQUIRE(latest->positions.size() == 4);
    CHECK(latest->positions.back().san == "c4");
}

TEST_CASE("Explicit TSV and packed aliases normalize only White and Black tags in a copy")
{
    Fixture fixture;
    const auto source = fixture.import("names.ocdb", R"PGN([Event "Doe J"]
[White "Doe J"]
[Black "van D. I."]
[WhiteFideId "123"]
1.e4 {Doe J} (1.d4) e5 *

[White "Doe Jane"]
[Black "Unknown"]
1.c4 *
)PGN", 2);
    const auto input = std::span(&source, 1);
    const auto templateFile = fixture.path / "template.tsv";
    REQUIRE(chesscore::export_player_names(input, templateFile) == 4);
    const auto tsv = fixture.path / "names.tsv";
    std::ofstream(tsv, std::ios::binary) << "\xef\xbb\xbf" "alias\tfamily\tgiven\tparticle\tsuffix\r\n"
        "Doe J\tDoe\tJane\t\tJr.\r\nvan D. I.\tDijk\tIván\tvan\t\r\nDoe Jane\t\t\t\t\r\n"
        << std::string(128, 'A') << "\t" << std::string(256, 'B') << "\t\t\t\r\n";
    const auto packed = fixture.path / "names.bin";
    REQUIRE(chesscore::pack_player_names(tsv, packed) == 3);
    const auto first = fixture.path / "normalized.ocdb";
    const auto second = fixture.path / "normalized-from-pack.ocdb";
    const auto textResult = chesscore::normalize_player_names(input, tsv, first);
    const auto packResult = chesscore::normalize_player_names(input, packed, second);
    REQUIRE(textResult);
    REQUIRE(packResult);
    CHECK(textResult->games == 2);
    CHECK(textResult->replacements == 2);
    CHECK(packResult->replacements == 2);
    std::ostringstream fromText;
    std::ostringstream fromPack;
    REQUIRE(chesscore::export_pgn(first, fromText) == 2);
    REQUIRE(chesscore::export_pgn(second, fromPack) == 2);
    CHECK(fromText.str() == fromPack.str());
    CHECK(fromText.str().contains("[White \"Doe, Jane, Jr.\"]"));
    CHECK(fromText.str().contains("[Black \"van Dijk, Iván\"]"));
    CHECK(fromText.str().contains("[White \"Doe Jane\"]"));
    CHECK(fromText.str().contains("[Event \"Doe J\"]"));
    CHECK(fromText.str().contains("[WhiteFideId \"123\"]"));
    CHECK(fromText.str().contains("{Doe J}"));
    CHECK(chesscore::game_headers(source.path, 0, 1)->front().white == "Doe J");

    std::stop_source cancelled;
    cancelled.request_stop();
    const auto unpublished = fixture.path / "cancelled.ocdb";
    CHECK_FALSE(chesscore::normalize_player_names(input, tsv, unpublished, cancelled.get_token()));
    CHECK_FALSE(fs::exists(unpublished));
    CHECK_FALSE(chesscore::normalize_player_names(input, templateFile, unpublished));
    const auto conflict = fixture.path / "conflict.tsv";
    std::ofstream(conflict) << "alias\tfamily\tgiven\tparticle\tsuffix\nDoe\tDoe\tJane\t\t\nDoe\tDoe\tJohn\t\t\n";
    CHECK_FALSE(chesscore::pack_player_names(conflict, fixture.path / "conflict.bin"));
}

TEST_CASE("A long study keeps preview positions bounded")
{
    Fixture fixture;
    std::string pgn("[Event \"Long study\"]\n\n");
    for (std::size_t i = 0; i <= chesscore::preview_plies / 4; ++i) pgn += "Nf3 Nf6 Ng1 Ng8 ";
    pgn += "*\n";
    const auto source = fixture.import("long.ocdb", std::move(pgn), 1);
    const auto preview = chesscore::read_game_preview(source, 0);
    REQUIRE(preview);
    CHECK(preview->positions.size() == chesscore::preview_plies + 1);
    CHECK(preview->truncated);
}

TEST_CASE("Opening tree finds transpositions across sources and counts the first visit only")
{
    Fixture fixture;
    const std::array sources{fixture.import("one.ocdb", R"PGN([White "Alice"]
1.Nf3 d5 2.d4 Nf6 1-0

[White "Bob"]
1.d4 d5 2.Nf3 Nf6 0-1

[White "Carol"]
1.d4 d5 2.c4 (2.Nf3 e6) 1/2-1/2

[White "Dan"]
1.Nf3 Nf6 2.Ng1 Ng8 3.e4 *
)PGN", 4), fixture.import("two.ocdb", R"PGN([White "Alice"]
1.d4 d5 2.Nf3 e6 1/2-1/2

[White "Eve"]
1.d4 d5 2.Nf3 *

[White "Fred"]
1.d4 d5 2.Nf3 e6 *
)PGN", 3)};
    const chesscore::PositionQuery query{"rnbqkbnr/ppp1pppp/8/3p4/3P4/5N2/PPP1PPPP/RNBQKB1R b KQkq - 15 40"};
    std::uint64_t progress = 0;
    auto index = chesscore::PositionIndex::build(sources, {}, [&](auto n, auto) { progress = n; }, 1);
    REQUIRE(index);
    CHECK(progress == 7);
    for (auto* use : {index->get(), static_cast<const chesscore::PositionIndex*>(nullptr)}) {
        const auto tree = chesscore::search_position(sources, query, use);
        REQUIRE(tree);
        CHECK(tree->matches == chesscore::GameSelection{0, 1, 4, 5, 6});
        CHECK(tree->ended == 1);
        REQUIRE(tree->moves.size() == 2);
        CHECK(tree->moves[0].san == "Nf6");
        CHECK(tree->moves[0].uci == "g8f6");
        CHECK(tree->moves[0].white == 1);
        CHECK(tree->moves[0].black == 1);
        CHECK(tree->moves[1].draws == 1);
        CHECK(tree->moves[1].unfinished == 1);
    }
    CHECK(chesscore::filter_games(sources, {"Alice", {}, {}, query}) == chesscore::GameSelection{0, 4});
    const auto start = chesscore::search_position(sources,
        {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"}, index->get());
    REQUIRE(start);
    REQUIRE(start->moves.size() == 2);
    CHECK(start->moves[0].games() == 5);
    CHECK(start->moves[1].games() == 2);
    CHECK_FALSE(chesscore::search_position(std::span(sources).first(1), query, index->get()));
    CHECK_FALSE(chesscore::search_position(sources, {"bad FEN"}));
    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(chesscore::PositionIndex::build(sources, stop.get_token()));
    CHECK_FALSE(chesscore::search_position(sources, query, nullptr, stop.get_token()));
}

TEST_CASE("Position search finds every main-line position through captures, promotions and custom starts")
{
    Fixture fixture;
    const std::array sources{fixture.import("walk.ocdb", R"PGN([Event "Promotion"]
1.h4 g5 2.hxg5 h6 3.gxh6 Nf6 4.h7 Rg8 5.hxg8=Q Nxg8 6.Nf3 1-0

[Event "Custom start"]
[SetUp "1"]
[FEN "4k3/1P6/8/8/8/8/6p1/4K3 w - - 0 1"]
1.b8=R+ Kd7 2.Rb7+ Kc6 3.Rg7 g1=N 4.Rxg1 1/2-1/2

[Event "Standard after a custom start"]
1.e4 (1.d4 d5) d5 2.exd5 Qxd5 3.-- Qxg2 4.Bxg2 *
)PGN", 3)};
    const auto index = chesscore::PositionIndex::build(sources, {}, {}, 1);
    REQUIRE(index);
    REQUIRE((*index)->saved());
    for (std::uint32_t game = 0; game < 3; ++game) {
        const auto preview = chesscore::read_game_preview(sources[0], game);
        REQUIRE(preview);
        for (const auto& position : preview->positions) {
            INFO(game << ": " << position.fen);
            for (auto* use : {index->get(), static_cast<const chesscore::PositionIndex*>(nullptr)}) {
                const auto tree = chesscore::search_position(sources, {position.fen}, use);
                REQUIRE(tree);
                CHECK(std::ranges::binary_search(tree->matches, game));
            }
        }
    }
}

TEST_CASE("Saved position indexes are reused, checked against their database and never hide edited games")
{
    Fixture fixture;
    const auto import = [&](const char* name, const char* first) {
        return fixture.import(name, std::string("[Event \"A\"]\n1.") + first + " *\n\n[Event \"B\"]\n1.d4 d5 *\n", 2);
    };
    const auto source = import("one.ocdb", "e4 e5");
    const std::span sources(&source, 1);
    const auto file = source.path / "positions.idx";
    const chesscore::PositionQuery e4{"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1"};
    const chesscore::PositionQuery c4{"rnbqkbnr/pppppppp/8/8/2P5/8/PP1PPPPP/RNBQKBNR b KQkq - 0 1"};
    const auto build = [&] { return chesscore::PositionIndex::build(sources, {}, {}, 1).value(); };
    const auto matches = [&](const chesscore::PositionQuery& query, const chesscore::PositionIndex* index) {
        return chesscore::search_position(sources, query, index).value().matches;
    };
    const auto damage = [&](std::streamoff offset, std::size_t length) {
        std::fstream stream(file, std::ios::binary | std::ios::in | std::ios::out);
        stream.seekp(offset);
        stream.write(std::string(length, '\0').data(), static_cast<std::streamsize>(length));
    };
    using Selection = chesscore::GameSelection;

    SECTION("Small sources and cancelled builds write nothing")
    {
        REQUIRE(chesscore::PositionIndex::build(sources));
        CHECK_FALSE(chesscore::PositionIndex::open(sources)->saved());
        std::stop_source stop;
        const auto cancelled = chesscore::PositionIndex::build(sources, stop.get_token(),
            [&](auto, auto) { stop.request_stop(); }, 1);
        CHECK_FALSE(cancelled);
        CHECK(std::ranges::distance(fs::directory_iterator(source.path)) == 4);
    }
    SECTION("A saved index is used without rebuilding it")
    {
        std::ofstream(source.path / "positions.pending") << "interrupted";
        CHECK(build()->saved());
        CHECK_FALSE(fs::exists(source.path / "positions.pending"));
        CHECK_FALSE(fs::exists(source.path / "positions.lock"));
        CHECK(fs::file_size(file) == 32 + 2 * 64);
        CHECK(matches(e4, chesscore::PositionIndex::open(sources).get()) == Selection{0});
        damage(32, 64); // An empty signature hides the first game, which shows that the file is read.
        CHECK(matches(e4, build().get()).empty());
        CHECK(matches(e4, nullptr) == Selection{0});
        CHECK(chesscore::filter_games(sources, {{}, {}, {}, e4}) == Selection{});
    }
    SECTION("Edited games are always searched")
    {
        const auto before = build();
        auto editor = chesscore::open_game_editor(source, 0).value();
        const auto root = editor->node(0).children.at(0);
        editor->remove_move(root);
        const auto move = editor->prepare_move(0, 10, 26, '\0');
        REQUIRE(move);
        editor->insert_move(move->node, 0);
        REQUIRE(editor->save());
        const auto written = fs::last_write_time(file);
        for (const auto& index : {before, build()}) {
            CHECK(matches(c4, index.get()) == Selection{0});
            CHECK(matches(e4, index.get()).empty());
        }
        CHECK(fs::last_write_time(file) == written);
        // The index describes the base records even when it is built after the edit.
        std::ifstream first(file, std::ios::binary);
        const std::string original((std::istreambuf_iterator<char>(first)), {});
        first.close();
        REQUIRE(fs::remove(file));
        REQUIRE(build()->saved());
        std::ifstream second(file, std::ios::binary);
        CHECK(std::string((std::istreambuf_iterator<char>(second)), {}) == original);
    }
    SECTION("Truncated, unknown and foreign indexes are rebuilt")
    {
        REQUIRE(build()->saved());
        fs::resize_file(file, fs::file_size(file) - 1);
        CHECK_FALSE(chesscore::PositionIndex::open(sources)->saved());
        CHECK(matches(e4, build().get()) == Selection{0});
        damage(8, 4);
        CHECK_FALSE(chesscore::PositionIndex::open(sources)->saved());
        CHECK(matches(e4, build().get()) == Selection{0});
        const auto other = import("two.ocdb", "c4 c5"); // The same sizes, with different moves.
        REQUIRE(chesscore::PositionIndex::build(std::span(&other, 1), {}, {}, 1).value()->saved());
        fs::copy_file(other.path / "positions.idx", file, fs::copy_options::overwrite_existing);
        CHECK_FALSE(chesscore::PositionIndex::open(sources)->saved());
        CHECK(matches(e4, build().get()) == Selection{0});
    }
    SECTION("An index that cannot be saved stays in memory")
    {
        REQUIRE(fs::create_directories(file / "blocked"));
        const auto index = build();
        CHECK_FALSE(index->saved());
        CHECK(matches(e4, index.get()) == Selection{0});
        CHECK_FALSE(fs::exists(source.path / "positions.pending"));
    }
}

TEST_CASE("Exact positions distinguish rights, legal en passant, side to move and Chess960")
{
    Fixture fixture;
    const std::array sources{fixture.import("rights.ocdb", R"PGN([Event "EP"]
1.e4 a6 2.e5 d5 3.exd6 *

[Event "Castle"]
[FEN "4k3/8/8/8/8/8/8/4K2R w K - 0 1"]
1.O-O *

[Event "Other rules"]
[Variant "Chess960"]
[FEN "4k3/8/8/8/8/8/8/4K2R w H - 0 1"]
1.O-O *
)PGN", 3)};
    const auto index = chesscore::PositionIndex::build(sources, {}, {}, 1);
    REQUIRE(index);
    REQUIRE((*index)->saved());
    const auto find = [&](std::string fen, bool variant = false) {
        return chesscore::search_position(sources, {fen, variant}, index->get()).value();
    };
    const std::string ep = "rnbqkbnr/1pp1pppp/p7/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq ";
    CHECK(find(ep + "- 0 3").matches.empty());
    CHECK(find(ep + "d6 0 3").moves.at(0).san == "exd6");
    const std::string castle = "4k3/8/8/8/8/8/8/4K2R ";
    CHECK(find(castle + "w - - 0 1").matches.empty());
    CHECK(find(castle + "b K - 0 1").matches.empty());
    CHECK(find(castle + "w K - 0 1").matches == chesscore::GameSelection{1});
    CHECK(find(castle + "w H - 0 1", true).matches == chesscore::GameSelection{2});
}

TEST_CASE("A rating pool keeps the largest group of players whose results can be compared")
{
    Fixture fixture;
    const auto game = [](std::string white, std::string black, std::string result) {
        return "[White \"" + white + "\"]\n[Black \"" + black + "\"]\n[Result \"" + result + "\"]\n\n1.e4 " + result + "\n\n";
    };

    SECTION("Named cases")
    {
        const auto first = fixture.import("one.ocdb", game("M\xc3\xbcller", "Smith", "1-0") + game("Smith", "Jones", "1/2-1/2")
            + game("Jones", "M\xc3\xbcller", "1-0") + game("Unbeaten", "Smith", "1-0") + game("Jones", "Winless", "1-0"), 5);
        const auto second = fixture.import("two.ocdb", game("Far", "Away", "1/2-1/2") + game("Smith", "Jones", "*")
            + game("?", "Smith", "1-0") + game("Smith", "Smith", "1-0") + game("Smith", "M\xc3\xbcller", "1-0"), 5);
        const std::array sources{first, second};
        const auto pool = chesscore::build_rating_pool(sources).value();
        REQUIRE(pool.players.size() == 3);
        CHECK(pool.players[0].name == "M\xc3\xbcller");
        CHECK(pool.players[0].wins == 1);
        CHECK(pool.players[0].losses == 2);
        CHECK(pool.players[1].wins == 1);
        CHECK(pool.players[1].draws == 1);
        CHECK(pool.players[1].losses == 1);
        CHECK(pool.games.size() == 4);
        CHECK(pool.unfinished == 1);
        CHECK(pool.unnamed == 2);
        CHECK(pool.other_players == 4);
        CHECK(pool.other_games == 3);

        const auto file = fixture.path / "games.pgn";
        REQUIRE(chesscore::write_rating_games(pool, file));
        std::ifstream input(file, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(input), {}};
        CHECK(text.starts_with("[White \"0\"]\n[Black \"1\"]\n[Result \"1-0\"]\n\n1-0\n\n[White \"1\"]"));

        // Only the selected games count.
        const chesscore::GameSelection selection{1, 3};
        const auto drawn = chesscore::build_rating_pool(sources, &selection).value();
        CHECK(drawn.players.size() == 2);
        CHECK(drawn.other_players == 1);
        const chesscore::GameSelection decisive{0};
        const auto none = chesscore::build_rating_pool(sources, &decisive).value();
        CHECK(none.players.empty());
        CHECK(none.other_games == 1);
        std::stop_source stop;
        stop.request_stop();
        CHECK_FALSE(chesscore::build_rating_pool(sources, nullptr, 1, stop.get_token()));
    }

    SECTION("Random results match an exhaustive search")
    {
        std::mt19937 random(7);
        for (int round = 0; round < 30; ++round) {
            constexpr std::size_t players = 24;
            std::array<std::array<bool, players>, players> reach{};
            std::vector<std::array<std::size_t, 2>> pairs;
            std::string text;
            const auto count = 12 + random() % 40;
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t white = random() % players, black = (white + 1 + random() % (players - 1)) % players;
                const auto result = random() % 5;
                if (result != 0) reach[black][white] = true;
                if (result != 1 && result != 2) reach[white][black] = true;
                pairs.push_back({white, black});
                text += game("P" + std::to_string(white), "P" + std::to_string(black),
                    result == 0 ? "0-1" : result <= 2 ? "1-0" : "1/2-1/2");
            }
            for (std::size_t k = 0; k < players; ++k)
                for (std::size_t i = 0; i < players; ++i)
                    for (std::size_t j = 0; j < players; ++j)
                        if (reach[i][k] && reach[k][j]) reach[i][j] = true;
            std::size_t largest = 0;
            for (std::size_t i = 0; i < players; ++i) {
                largest = std::max(largest, static_cast<std::size_t>(std::ranges::count_if(pairs, [&](const auto& pair) {
                    return reach[i][pair[0]] && reach[pair[0]][i] && reach[i][pair[1]] && reach[pair[1]][i];
                })));
            }
            const std::array sources{fixture.import(("random-" + std::to_string(round) + ".ocdb").c_str(), text, count)};
            const auto pool = chesscore::build_rating_pool(sources).value();
            CHECK(pool.games.size() == largest);
            CHECK(pool.games.size() + pool.other_games == count);

            // A minimum number of games holds inside the group that remains, which is still one group.
            const auto limited = chesscore::build_rating_pool(sources, nullptr, 3).value();
            CHECK(limited.games.size() + limited.other_games == count);
            CHECK(std::ranges::all_of(limited.players, [](const auto& player) { return player.wins + player.draws + player.losses >= 3; }));
            if (limited.games.empty()) continue;
            std::string again;
            for (const auto& rated : limited.games)
                again += game(limited.players[rated.white].name, limited.players[rated.black].name,
                    rated.result == chesscore::RatedResult::draw ? "1/2-1/2" : rated.result == chesscore::RatedResult::white_win ? "1-0" : "0-1");
            const std::array rest{fixture.import(("limited-" + std::to_string(round) + ".ocdb").c_str(), again, limited.games.size())};
            CHECK(chesscore::build_rating_pool(rest).value().games.size() == limited.games.size());
        }
    }
}

TEST_CASE("Crosstables order the players and keep the games of every round")
{
    Fixture fixture;
    const auto game = [](std::string white, std::string black, std::string result, std::string round, std::string elos = {}) {
        return "[White \"" + white + "\"]\n[Black \"" + black + "\"]\n[Round \"" + round + "\"]\n[Result \"" + result + "\"]\n"
            + elos + "\n1.e4 " + result + "\n\n";
    };
    // A round robin in two sources. A and D tie on points, and A beat the stronger opponent.
    const auto first = fixture.import("one.ocdb", game("B", "A", "0-1", "3.1", "[WhiteElo \"2400\"]\n[BlackElo \"2500\"]\n")
        + game("C", "D", "1/2-1/2", "3.2") + game("A", "C", "1/2-1/2", "1"), 3);
    const auto second = fixture.import("two.ocdb", game("B", "D", "1-0", "1") + game("D", "A", "1-0", "2")
        + game("C", "B", "0-1", "02") + game("?", "A", "1-0", "2") + game("A", "D", "*", "?"), 5);
    const std::array sources{first, second};
    const auto table = chesscore::build_crosstable(sources).value();
    REQUIRE(table.players.size() == 4);
    CHECK(table.round_robin);
    CHECK_FALSE(table.too_many_players);
    CHECK(table.unnamed == 1);
    // B 2, A 1.5, D 1.5, C 1. A: beat B (2) and drew C (1). D: beat A (1.5) and drew C (1).
    CHECK(table.players[0].name == "B");
    CHECK(table.players[0].half_points == 4);
    CHECK(table.players[0].tiebreak == 2.5);
    CHECK(table.players[1].name == "A");
    CHECK(table.players[1].tiebreak == 2.5);
    CHECK(table.players[2].name == "D");
    CHECK(table.players[2].tiebreak == 2.0);
    CHECK(table.players[3].name == "C");
    CHECK(table.players[1].elo == 2500);
    CHECK(table.players[1].performance == 3200);
    CHECK(table.players[0].performance == 1700);
    CHECK(table.players[3].performance == 0);
    CHECK(table.players[1].games == 3);
    REQUIRE(table.games.size() == 7);
    CHECK(std::ranges::equal(table.games, std::array{1, 1, 2, 2, 3, 3, 0}, {}, &chesscore::CrosstableGame::round));
    CHECK(table.games[0].ordinal == 2);
    CHECK(table.games[4].ordinal == 0);
    CHECK(table.games[4].white == 0);
    CHECK(table.games[4].black == 1);
    CHECK(table.games[4].white_half_points == 0);
    CHECK(table.games[6].ordinal == 7);
    CHECK_FALSE(table.games[6].finished);

    const chesscore::GameSelection selection{2, 5};
    const auto part = chesscore::build_crosstable(sources, &selection).value();
    CHECK(part.players.size() == 3);
    CHECK(part.games[1].ordinal == 5);
    CHECK(chesscore::build_crosstable(sources, nullptr, 4).value().players.size() == 4);
    const auto limited = chesscore::build_crosstable(sources, nullptr, 3).value();
    CHECK(limited.too_many_players);
    CHECK(limited.players.empty());
    CHECK(chesscore::build_crosstable({}).value().players.empty());

    // Eight players and one round are not a round robin. The winners' opponents scored nothing.
    std::string swiss;
    for (int i = 0; i < 8; i += 2) swiss += game("P" + std::to_string(i), "P" + std::to_string(i + 1), i == 0 ? "1/2-1/2" : "1-0", "1");
    const std::array open{fixture.import("swiss.ocdb", swiss, 4)};
    const auto rounds = chesscore::build_crosstable(open).value();
    CHECK_FALSE(rounds.round_robin);
    CHECK(rounds.players[0].name == "P2");
    CHECK(rounds.players[0].tiebreak == 0);
    CHECK(rounds.players[3].name == "P0");
    CHECK(rounds.players[3].tiebreak == 0.5);
}
