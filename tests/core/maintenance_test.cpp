#include <chesscore/database.hpp>
#include <chesscore/game_editor.hpp>
#include <chesscore/maintenance.hpp>
#include <chesscore/opening_tree.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>

namespace {

namespace fs = std::filesystem;

struct Area {
    fs::path path = fs::current_path() / ("ocdb-maintenance-" + std::to_string(std::random_device{}()));

    Area() { REQUIRE(fs::create_directory(path)); }
    ~Area() { std::error_code error; fs::remove_all(path, error); }
};

std::string contents(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void replace(const fs::path& path, std::string_view bytes)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(output.good());
}

fs::path sibling(fs::path path, const char* suffix) { return path += suffix; }

std::string pgn(int games)
{
    std::string text;
    for (int i = 0; i < games; ++i) {
        text += "[Event \"Event " + std::to_string(i) + "\"]\n[White \"Player " + std::to_string(i % 7) + "\"]\n[Result \"1-0\"]\n\n" +
            (i % 3 == 0 ? "1. e4 {A comment} e5 (1... c5 2. Nf3 (2. c3 d5)) 2. Nf3 Nc6 $1 1-0\n\n" : "1. d4 d5 2. c4 e6 3. Nc3 1-0 {After}\n\n");
    }
    return text;
}

fs::path create(const Area& area, const char* name, int games)
{
    std::istringstream input(pgn(games));
    const auto path = area.path / name;
    REQUIRE(chesscore::import_pgn(input, path) == static_cast<std::uint64_t>(games));
    return path;
}

std::string exported(const fs::path& database)
{
    std::ostringstream output;
    REQUIRE(chesscore::export_pgn(database, output));
    return output.str();
}

void comment(const fs::path& database, std::uint64_t game, const std::string& text)
{
    const auto source = chesscore::open_game_source(database);
    REQUIRE(source);
    const auto editor = chesscore::open_game_editor(*source, game);
    REQUIRE(editor);
    (*editor)->set_annotations(1, {}, {{chesscore::MoveAnnotation::Kind::comment, text}});
    const auto saved = (*editor)->save();
    INFO((saved ? "" : saved.error()));
    REQUIRE(saved);
}

}

TEST_CASE("A database check compares checksums, adds missing ones and finds changed bytes")
{
    Area area;
    const auto database = create(area, "games.ocdb", 5000);
    const auto untouched = contents(database / "moves.dat");

    auto check = chesscore::check_database(database);
    REQUIRE(check);
    REQUIRE(check->games == 5000);
    REQUIRE(check->compared);
    REQUIRE(check->problem_count == 0);

    // Databases from before 0.18.0 have no checksums.
    const auto written = contents(database / "checksums.bin");
    fs::remove(database / "checksums.bin");
    check = chesscore::check_database(database);
    REQUIRE(check);
    REQUIRE_FALSE(check->compared);
    REQUIRE(check->recorded);
    REQUIRE(contents(database / "checksums.bin") == written);

    // A changed comment is still a readable game, so only the checksum shows it.
    auto changed = untouched;
    changed[changed.find("A comment", changed.size() / 2)] = 'B';
    replace(database / "moves.dat", changed);
    check = chesscore::check_database(database);
    REQUIRE(check);
    REQUIRE(check->damaged_games == 0);
    REQUIRE(check->problem_count == 1);
    REQUIRE(check->problems.front().message.contains("moves.dat has changed"));

    replace(database / "moves.dat", untouched);
    auto checksums = written;
    checksums[40] ^= 1;
    replace(database / "checksums.bin", checksums);
    check = chesscore::check_database(database);
    REQUIRE(check);
    REQUIRE(check->problem_count == 1);
    REQUIRE(check->problems.front().message.contains("checksums.bin"));

    REQUIRE_FALSE(chesscore::check_database(area.path / "missing.ocdb"));
    std::stop_source stopped;
    stopped.request_stop();
    REQUIRE(chesscore::check_database(database, stopped.get_token()).error() == "cancelled");
}

TEST_CASE("A damaged game is named and the others can be copied out")
{
    Area area;
    const auto database = create(area, "games.ocdb", 300);
    comment(database, 10, "Kept edit");
    comment(database, 11, "Lost edit");

    const auto index = contents(database / "games.idx");
    const auto offset = [&](std::size_t game) {
        std::uint64_t value = 0;
        for (int i = 7; i >= 0; --i) value = value << 8 | static_cast<unsigned char>(index[game * 16 + static_cast<std::size_t>(i)]);
        return static_cast<std::size_t>(value);
    };
    auto moves = contents(database / "moves.dat");
    for (const std::size_t game : {10, 42}) {
        for (std::size_t i = offset(game); i < offset(game) + 4; ++i) moves[i] = '\xff';
    }
    replace(database / "moves.dat", moves);
    replace(database / "edits" / "11.bin", "nonsense");

    const auto check = chesscore::check_database(database);
    REQUIRE(check);
    REQUIRE(check->edited == 2);
    REQUIRE(check->damaged_games == 1);
    const auto named = [&](std::uint64_t game) {
        return std::ranges::count(check->problems, std::optional(game), &chesscore::DatabaseProblem::game);
    };
    REQUIRE(named(10) == 1);
    REQUIRE(named(11) == 1);
    REQUIRE(named(42) == 1);

    const auto copy = chesscore::salvage_database(database, area.path / "copy.ocdb");
    INFO((copy ? "" : copy.error()));
    REQUIRE(copy);
    REQUIRE(copy->games == 299);
    REQUIRE(copy->skipped == 1);
    REQUIRE(copy->restored == 1);
    const auto text = exported(area.path / "copy.ocdb");
    REQUIRE(text.contains("Kept edit"));
    REQUIRE(text.contains("[Event \"Event 11\"]"));
    REQUIRE_FALSE(text.contains("[Event \"Event 42\"]"));
    const auto checked = chesscore::check_database(area.path / "copy.ocdb");
    REQUIRE(checked);
    REQUIRE(checked->problem_count == 0);

    // A lost tail and a damaged header leave the games before it.
    moves.resize(offset(200) + 1);
    replace(database / "moves.dat", moves);
    replace(database / "header.bin", "x");
    const auto tail = chesscore::salvage_database(database, area.path / "tail.ocdb");
    REQUIRE(tail);
    REQUIRE(tail->games == 199);
    REQUIRE_FALSE(chesscore::salvage_database(database, area.path / "tail.ocdb"));
}

TEST_CASE("Random damage never stops a check")
{
    Area area;
    const auto database = create(area, "games.ocdb", 40);
    std::mt19937 random(18);
    for (const auto* name : {"moves.dat", "games.idx", "header.bin", "checksums.bin"}) {
        const auto original = contents(database / name);
        for (int round = 0; round < 150; ++round) {
            auto damaged = original;
            for (int i = 0; i < 1 + round % 5; ++i) damaged[random() % damaged.size()] = static_cast<char>(random());
            if (round % 10 == 0) damaged.resize(random() % damaged.size());
            if (damaged == original) continue;
            replace(database / name, damaged);
            const auto check = chesscore::check_database(database);
            if (check) REQUIRE(check->problem_count > 0);
            (void)chesscore::export_databases(std::span(&database, 1), area.path / "out.pgn");
            fs::remove(area.path / "out.pgn");
        }
        replace(database / name, original);
    }
    REQUIRE(chesscore::check_database(database)->problem_count == 0);
}

TEST_CASE("A wrong position index is removed")
{
    Area area;
    const auto database = create(area, "games.ocdb", 50);
    const auto source = chesscore::open_game_source(database);
    REQUIRE(source);
    REQUIRE((*chesscore::PositionIndex::build(std::span(&*source, 1), {}, {}, 1))->saved());
    comment(database, 3, "The index describes the original record");
    auto check = chesscore::check_database(database);
    REQUIRE(check);
    REQUIRE(check->problem_count == 0);
    REQUIRE_FALSE(check->index_removed);

    auto index = contents(database / "positions.idx");
    index[index.size() - 10] ^= 8;
    replace(database / "positions.idx", index);
    check = chesscore::check_database(database);
    REQUIRE(check);
    REQUIRE(check->index_removed);
    REQUIRE_FALSE(fs::exists(database / "positions.idx"));
}

TEST_CASE("Compaction merges edited games and keeps every game and its number")
{
    Area area;
    const auto database = create(area, "games.ocdb", 500);
    const auto nothing = chesscore::compact_database(database);
    REQUIRE(nothing);
    REQUIRE(nothing->merged == 0);

    for (const std::uint64_t game : {0, 250, 499}) comment(database, game, "Edit " + std::to_string(game));
    const auto before = exported(database);
    const auto source = chesscore::open_game_source(database);
    const auto open = chesscore::open_game_editor(*source, 250);
    REQUIRE(open);

    replace(database / "notes.txt", "mine");
    REQUIRE(chesscore::compact_database(database).error().contains("notes.txt"));
    fs::remove(database / "notes.txt");
    // The Windows code page has none of these characters.
    const auto other = database / "edits" / fs::path(u8"棋譜.txt");
    replace(other, "mine");
    REQUIRE(chesscore::check_database(database)->problem_count == 0);
    const auto refused = chesscore::compact_database(database).error();
    REQUIRE(refused.contains(reinterpret_cast<const char*>(u8"棋譜.txt")));
    fs::remove(other);

    const auto compacted = chesscore::compact_database(database);
    INFO((compacted ? "" : compacted.error()));
    REQUIRE(compacted);
    REQUIRE(compacted->merged == 3);
    REQUIRE(compacted->games == 500);
    REQUIRE_FALSE(fs::exists(database / "edits"));
    REQUIRE(exported(database) == before);
    REQUIRE(chesscore::check_database(database)->problem_count == 0);
    REQUIRE(std::distance(fs::directory_iterator(area.path), {}) == 1);

    // A game that was open before the compaction can still be saved.
    (*open)->set_annotations(1, {}, {{chesscore::MoveAnnotation::Kind::comment, "Later"}});
    REQUIRE((*open)->save());
    REQUIRE(exported(database).contains("Later"));
}

TEST_CASE("Compaction gives way to a game that was saved while it ran")
{
    Area area;
    const auto database = create(area, "games.ocdb", 60000);
    comment(database, 0, "First");
    bool saved = false;
    const auto compacted = chesscore::compact_database(database, {}, [&](std::uint64_t, std::uint64_t) {
        if (!saved) comment(database, 1, "Second");
        saved = true;
    });
    REQUIRE(saved);
    REQUIRE_FALSE(compacted);
    REQUIRE(compacted.error().contains("saved in the meantime"));
    const auto text = exported(database);
    REQUIRE(text.contains("{First}"));
    REQUIRE(text.contains("{Second}"));
    REQUIRE(std::distance(fs::directory_iterator(area.path), {}) == 1);
    REQUIRE(chesscore::compact_database(database)->merged == 2);
}

TEST_CASE("An interrupted compaction leaves one whole database")
{
    Area area;
    const auto database = create(area, "games.ocdb", 20);
    comment(database, 5, "Edit");
    const auto before = exported(database);
    const auto old = sibling(database, ".before-compaction");
    const auto staging = sibling(database, ".compacting");

    // Between the two renames.
    fs::rename(database, old);
    create(area, "games.ocdb.compacting", 20);
    const auto source = chesscore::open_game_source(database);
    INFO((source ? "" : source.error()));
    REQUIRE(source);
    REQUIRE(exported(database) == before);
    REQUIRE_FALSE(fs::exists(old));
    REQUIRE(chesscore::compact_database(database)->merged == 1);
    REQUIRE_FALSE(fs::exists(staging));

    // After them, before the old files were deleted.
    create(area, "games.ocdb.before-compaction", 20);
    REQUIRE(chesscore::open_game_source(database));
    REQUIRE_FALSE(fs::exists(old));
    REQUIRE(exported(database) == before);
}

TEST_CASE("What an interrupted import or export left does not block the next one")
{
    Area area;
    const auto database = area.path / "games.ocdb";
    const auto staging = sibling(database, ".importing");
    fs::create_directory(staging);
    replace(staging / "games.idx", "partial");
    replace(staging / "moves.dat", "partial");
    create(area, "games.ocdb", 3);
    REQUIRE_FALSE(fs::exists(staging));
    REQUIRE(chesscore::check_database(database)->problem_count == 0);

    // Files that Homebase did not write are never deleted.
    const auto other = area.path / "other.ocdb";
    fs::create_directory(sibling(other, ".importing"));
    replace(sibling(other, ".importing") / "notes.txt", "mine");
    std::istringstream input(pgn(1));
    REQUIRE(chesscore::import_pgn(input, other).error().contains("notes.txt"));
    REQUIRE(contents(sibling(other, ".importing") / "notes.txt") == "mine");

    const auto output = area.path / "games.pgn";
    replace(sibling(output, ".homebase-export"), "partial");
    REQUIRE(chesscore::export_databases(std::span(&database, 1), output) == 3);
    REQUIRE_FALSE(fs::exists(sibling(output, ".homebase-export")));
    REQUIRE(contents(output) == exported(database));
}
