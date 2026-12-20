#include <chesscore/pgn_source.hpp>
#include <chesscore/source_game.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>

using namespace chesscore;

namespace {

namespace fs = std::filesystem;

class Folder {
public:
    Folder() : path_(fs::temp_directory_path() / ("homebase-source-" + std::to_string(std::random_device{}()))) { fs::create_directory(path_); }
    ~Folder()
    {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    [[nodiscard]] fs::path write(const char* name, std::string_view text) const
    {
        std::ofstream(path_ / name, std::ios::binary) << text;
        return path_ / name;
    }
    [[nodiscard]] fs::path file(const char* name) const { return path_ / name; }

private:
    fs::path path_;
};

std::string contents(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator(file), {}};
}

std::shared_ptr<PgnSource> indexed(const fs::path& path)
{
    auto source = PgnSource::open(path);
    REQUIRE(source);
    REQUIRE((*source)->scan());
    REQUIRE((*source)->status().complete);
    return *source;
}

std::vector<std::string> column(const PgnSource& source, PgnColumn column)
{
    std::vector<std::string> values;
    for (std::uint32_t i = 0; i < source.status().games; ++i) values.push_back(source.value(i, column));
    return values;
}

SourceGame parsed(std::string_view text)
{
    auto game = read_source_game(text);
    INFO(text);
    if (game.problem) INFO(game.problem->message);
    REQUIRE_FALSE(game.problem);
    return game;
}

std::size_t find_move(const SourceGame& game, std::string_view san)
{
    const auto found = std::ranges::find_if(game.moves, [&](const SourceMove& move) { return move.position.san == san; });
    REQUIRE(found != game.moves.end());
    return static_cast<std::size_t>(found - game.moves.begin());
}

int square(std::string_view name) { return (name[1] - '1') * 8 + name[0] - 'a'; }

// Plays a move after another and returns the new text. The result must read back with the move at the focus.
std::string played(std::string_view text, std::string_view after, std::string_view from, std::string_view to)
{
    const auto game = parsed(text);
    const auto move = after.empty() ? 0 : find_move(game, after);
    const auto change = play_source_move(text, game, move, square(from), square(to), '\0');
    REQUIRE(change);
    const auto result = apply_change(text, *change);
    INFO(result);
    const auto next = parsed(result);
    const auto& position = next.moves[next.move_at(change->focus)].position;
    CHECK(position.uci == std::string(from) + std::string(to));
    CHECK(next.moves[next.move_at(change->focus)].san.begin == change->focus);
    return result;
}

}

TEST_CASE("A source game knows where its moves, comments and variations are")
{
    const std::string text =
        "[Event \"A \\\"B\\\"\"]\n[Result \"1-0\"]\n\n{Start} 1. e4 $1 {king pawn} (1.d4 d5 (1... Nf6!? 2.c4)) 1... e5!\n2. Nf3 ;line\nNc6 1-0 {end}\n\n";
    const auto game = parsed(text);
    REQUIRE(game.tags.size() == 2);
    CHECK(game.tags[0].value == "A \"B\"");
    CHECK(text.substr(game.tags[0].value_span.begin, game.tags[0].value_span.end - game.tags[0].value_span.begin) == "A \\\"B\\\"");
    CHECK(text.substr(game.result.begin, 4) == "1-0 ");
    for (std::size_t i = 1; i < game.moves.size(); ++i) {
        const auto& move = game.moves[i];
        CHECK(text.substr(move.san.begin, move.san.end - move.san.begin) == move.position.san);
        CHECK(game.move_at(move.san.begin) == i);
        CHECK(game.move_at(move.begin) == i);
        for (const auto& note : move.after) {
            const auto source = text.substr(note.span.begin, note.span.end - note.span.begin);
            if (note.kind == MoveAnnotation::Kind::comment) CHECK(source == "{" + note.text + "}");
            else if (note.kind == MoveAnnotation::Kind::line_comment) CHECK(source == ";" + note.text + "\n");
            else CHECK((source == "$1" || source == "!" || source == "!?"));
        }
    }
    CHECK(game.move_at(0) == 0);
    const auto e4 = find_move(game, "e4");
    const auto d4 = find_move(game, "d4");
    const auto nf6 = find_move(game, "Nf6");
    const auto e5 = find_move(game, "e5");
    CHECK(game.moves[0].children == std::vector{e4, d4});
    CHECK(game.moves[d4].children.size() == 2);
    CHECK(text.substr(game.moves[nf6].begin, 7) == "1... Nf");
    CHECK(text.substr(game.moves[e5].begin, 7) == "1... e5");
    CHECK(text.substr(game.moves[d4].variation.begin, 5) == "(1.d4");
    CHECK(game.moves[d4].variation.end == game.moves[e4].tail);
    // After a variation closes, the text belongs to the move that it replaces.
    CHECK(game.move_at(game.moves[d4].variation.end) == e4);
    CHECK(game.move_at(game.moves[d4].variation.begin) == e4);
    CHECK(source_comment(game, e4) == "king pawn");
    CHECK(source_symbol(game, e4) == 1);
    CHECK(source_symbol(game, nf6) == 5);
}

TEST_CASE("Source problems keep the moves before them")
{
    const auto problem = [](std::string_view text, std::string_view message, std::size_t offset, std::size_t moves) {
        const auto game = read_source_game(text);
        INFO(text);
        REQUIRE(game.problem);
        CAPTURE(game.problem->message);
        CHECK(game.problem->message.contains(message));
        CHECK(game.problem->offset == offset);
        CHECK(game.moves.size() == moves);
    };
    problem("1. e4 e5 2. Ke3 Nf6 *", "illegal move: Ke3", 12, 3);
    problem("1. e4 e5 2. Nf3", "missing PGN result", 15, 4);
    problem("1. e4 xyz *", "unrecognized SAN", 6, 2);
    problem("1. e4 {open *", "unterminated", 6, 2);
    problem("1. e4 Kd7 2. zz *", "illegal move: Kd7", 6, 2);
    problem("1. e4 () e5 *", "empty variation", 7, 2);
    problem("1. e4 e5 * 1. d4 *", "text after", 11, 3);
    problem("[FEN \"nonsense\"]\n\n1. e4 *", "FEN", 16, 0);
    problem("", "empty", 0, 1);
    problem("[Result \"1-0\"]\n\n1. e4 0-1", "inconsistent", 22, 2);
    // Edits wait until the problem is gone, but tags can be corrected.
    const std::string text = "[Result \"1-0\"]\n\n1. e4 *";
    const auto game = read_source_game(text);
    CHECK_FALSE(play_source_move(text, game, 1, square("e7"), square("e5"), '\0'));
    CHECK_FALSE(set_source_comment(text, game, 1, "x"));
    const auto change = set_source_tag(text, game, "Result", "*");
    REQUIRE(change);
    CHECK(apply_change(text, *change) == "[Result \"*\"]\n\n1. e4 *");
}

TEST_CASE("Moves played into the source leave the rest of it alone")
{
    CHECK(played("*", "", "e2", "e4") == "1. e4 *");
    CHECK(played("[White \"A\"]\n\n*", "", "e2", "e4") == "[White \"A\"]\n\n1. e4 *");
    CHECK(played("{Intro} *", "", "e2", "e4") == "{Intro} 1. e4 *");
    CHECK(played("1. e4 *", "e4", "e7", "e5") == "1. e4 e5 *");
    CHECK(played("1. e4! *", "e4", "e7", "e5") == "1. e4! e5 *");
    CHECK(played("1. e4 {c} *", "e4", "e7", "e5") == "1. e4 {c} 1... e5 *");
    CHECK(played("1. e4 e5\n*", "e5", "g1", "f3") == "1. e4 e5 2. Nf3\n*");
    CHECK(played("1. e4 ;note\n*", "e4", "e7", "e5") == "1. e4 ;note\n1... e5 *");
    CHECK(played("1. e4{c}*", "e4", "e7", "e5") == "1. e4{c} 1... e5 *");
    // Elsewhere a new move becomes a variation, and Black's reply gets its number back.
    CHECK(played("1.e4 e5 2.Nf3 *", "", "d2", "d4") == "1.e4 (1. d4) 1... e5 2.Nf3 *");
    CHECK(played("1.e4 e5 2.Nf3 *", "e4", "c7", "c5") == "1.e4 e5 (1... c5) 2.Nf3 *");
    CHECK(played("1. e4 {c} (1. c4) 1... e5 *", "", "d2", "d4") == "1. e4 {c} (1. c4) (1. d4) 1... e5 *");
    CHECK(played("1. e4 (1. c4) e5 *", "c4", "e7", "e5") == "1. e4 (1. c4 e5) e5 *");
    CHECK(played("1. e4 (1. c4 $1) e5 *", "c4", "e7", "e5") == "1. e4 (1. c4 $1 e5) e5 *");
    // A recorded move is followed without an edit.
    CHECK(played("1. e4 (1. c4) e5 *", "", "c2", "c4") == "1. e4 (1. c4) e5 *");

    const std::string promotion = "[SetUp \"1\"]\n[FEN \"8/P6k/8/8/8/8/8/K7 w - - 0 1\"]\n\n*";
    const auto game = parsed(promotion);
    CHECK(play_source_move(promotion, game, 0, square("a7"), square("a8"), '\0').error() == BoardMoveError::promotion_required);
    CHECK(apply_change(promotion, play_source_move(promotion, game, 0, square("a7"), square("a8"), 'n').value()).ends_with("\n\n1. a8=N *"));
}

TEST_CASE("Comments, symbols, lines and tags are edited in the source")
{
    const auto comment = [](std::string_view text, std::string_view move, std::string_view value) {
        const auto game = parsed(text);
        const auto change = set_source_comment(text, game, move.empty() ? 0 : find_move(game, move), value);
        REQUIRE(change);
        const auto result = apply_change(text, *change);
        const auto after = parsed(result);
        CHECK(source_comment(after, move.empty() ? 0 : find_move(after, move)) == value);
        return result;
    };
    CHECK(comment("1. e4 e5 *", "e4", "best") == "1. e4 {best} 1... e5 *");
    CHECK(comment("1. e4 $1 e5 *", "e4", "best") == "1. e4 $1 {best} 1... e5 *");
    CHECK(comment("1. e4 {a} {b} e5 *", "e4", "c") == "1. e4 {c} {b} e5 *");
    CHECK(comment("1. e4 {a} e5 *", "e4", "") == "1. e4 e5 *");
    CHECK(comment("1. e4 *", "", "Intro") == "{Intro} 1. e4 *");
    CHECK_FALSE(set_source_comment("1. e4 *", parsed("1. e4 *"), 1, "a } b"));

    const auto symbol = [](std::string_view text, int nag) {
        const auto game = parsed(text);
        const auto change = set_source_symbol(text, game, find_move(game, "e4"), nag);
        REQUIRE(change);
        const auto result = apply_change(text, *change);
        const auto after = parsed(result);
        CHECK(source_symbol(after, find_move(after, "e4")) == nag);
        return result;
    };
    CHECK(symbol("1. e4 e5 *", 1) == "1. e4 $1 e5 *");
    CHECK(symbol("1. e4! e5 *", 4) == "1. e4?? e5 *");
    CHECK(symbol("1. e4 $1 $14 e5 *", 2) == "1. e4 $2 $14 e5 *");
    CHECK(symbol("1. e4 $1 $14 e5 *", 0) == "1. e4 $14 e5 *");
    CHECK(symbol("1. e4!? e5 *", 0) == "1. e4 e5 *");

    const auto remove = [](std::string_view text, std::string_view move) {
        const auto game = parsed(text);
        const auto change = delete_source_line(text, game, find_move(game, move));
        REQUIRE(change);
        const auto result = apply_change(text, *change);
        (void)parsed(result);
        return result;
    };
    CHECK(remove("1. e4 e5 2. Nf3 {x} Nc6 (2... d6) *", "Nf3") == "1. e4 e5 *");
    CHECK(remove("1. e4 (1. d4 d5) 1... e5 *", "d4") == "1. e4 1... e5 *");
    CHECK(remove("1. e4 (1. d4 d5) 1... e5 *", "d5") == "1. e4 (1. d4) 1... e5 *");
    CHECK(remove("1. e4 *", "e4") == "*");
    CHECK(remove("[White \"A\"]\n\n1. e4 e5\n*", "e4") == "[White \"A\"]\n\n*");
    CHECK(remove("1. e4 e5\n2. Nf3 ;x\n*", "Nf3") == "1. e4 e5\n*");
    CHECK_FALSE(delete_source_line("1. e4 (1. d4) *", parsed("1. e4 (1. d4) *"), 1));

    const auto tag = [](std::string_view text, std::string_view name, std::string_view value) {
        const auto change = set_source_tag(text, read_source_game(text), name, value);
        REQUIRE(change);
        return apply_change(text, *change);
    };
    const std::string game = "[Event \"E\"]\n[White \"A\"]\n[Result \"1-0\"]\n[ECO \"C20\"]\n\n1. e4 1-0";
    CHECK(tag(game, "White", "O \"K\" \\") == "[Event \"E\"]\n[White \"O \\\"K\\\" \\\\\"]\n[Result \"1-0\"]\n[ECO \"C20\"]\n\n1. e4 1-0");
    CHECK(tag(game, "Site", "S").starts_with("[Event \"E\"]\n[Site \"S\"]\n[White"));
    CHECK(tag(game, "Round", "2").starts_with("[Event \"E\"]\n[Round \"2\"]\n[White"));
    CHECK(tag(game, "Annotator", "N").contains("[ECO \"C20\"]\n[Annotator \"N\"]\n\n"));
    CHECK(tag(game, "Result", "0-1") == "[Event \"E\"]\n[White \"A\"]\n[Result \"0-1\"]\n[ECO \"C20\"]\n\n1. e4 0-1");
    CHECK(tag("1. e4 *", "White", "A") == "[White \"A\"]\n\n1. e4 *");
    CHECK_FALSE(set_source_tag(game, read_source_game(game), "Result", "won"));
    CHECK_FALSE(set_source_tag(game, read_source_game(game), "Bad name", "x"));
    const auto removed = remove_source_tag(game, read_source_game(game), "White");
    REQUIRE(removed);
    CHECK(apply_change(game, *removed) == "[Event \"E\"]\n[Result \"1-0\"]\n[ECO \"C20\"]\n\n1. e4 1-0");
}

TEST_CASE("The file index divides damaged files and reads their tags")
{
    const Folder folder;
    const auto source = indexed(folder.write("damaged.pgn",
        "\xef\xbb\xbf{File note}\n[Event \"One\"]\n[White \"M\xc3\xbcller\"]\n[White \"Second\"]\n\n1. e4 {[White \"No\"]\n[White \"Not a tag\"]} e5 1-0\n{after}\n\n"
        "[Site \"No event\"]\n[White \"B \\\"Q\\\"\"]\n\n1. d4\n\n"        // No result marker.
        "[Event \"Three\"]\n[White \"C\"]\n\n1. c4 {never closed *\n\n"  // An unclosed comment.
        "[Event \"Four\"]\r\n[White \"Garc\xed" "a\"]\r\n\r\n1. b3 *\r\n\r\n"  // Windows-1252 and other line breaks.
        "[Event \"Five\"] [White \"E\"] 1. a3 * ; tail\n"
        "[Event \"Six\"]\n[White \"F\"]\n\n%[Event \"escaped\"]\n*"));
    CHECK(column(*source, PgnColumn::white) == std::vector<std::string>{"M\xc3\xbcller", "B \"Q\"", "C", "Garc\xc3\xad" "a", "E", "F"});
    CHECK(column(*source, PgnColumn::event) == std::vector<std::string>{"One", "", "Three", "Four", "Five", "Six"});
    CHECK(source->status().utf8);
    CHECK(source->status().windows1252);
    CHECK(source->read(3)->kind == PgnTextKind::windows1252);
    CHECK(source->read(3)->text == "[Event \"Four\"]\n[White \"Garc\xc3\xad" "a\"]\n\n1. b3 *");
    CHECK(source->read(0)->text.starts_with("{File note}\n[Event"));
    CHECK_FALSE(source->read(6));

    const auto problems = source->check();
    REQUIRE(problems);
    REQUIRE(problems->size() == 2);
    CHECK(problems->at(0).game == 1);
    CHECK(problems->at(1).game == 2);

    const auto empty = indexed(folder.write("empty.pgn", ""));
    CHECK(empty->status().games == 0);
    CHECK(empty->check()->empty());
    CHECK_FALSE(PgnSource::open(folder.file("missing.pgn")));
}

TEST_CASE("Parallel indexing divides a large file as one pass does")
{
    // Games of very different lengths, some longer than a block, with text that looks like tags in comments.
    std::string text;
    std::vector<std::string> names;
    std::mt19937 random(7);
    while (text.size() < 40'000'000) {
        const auto name = "Player " + std::to_string(names.size());
        names.push_back(name);
        text += "[Event \"E" + std::to_string(names.size() % 50) + "\"]\n[White \"" + name + "\"]\n\n1. e4 {";
        const auto length = names.size() == 3 ? 20'000'000 : random() % 4000;
        for (std::size_t i = 0; i < length; i += 25) text += random() % 9 ? "a line of a long comment\n" : "[Event \"inside\"]\n[White\n\xc3\xa9\n";
        text += "} e5 1-0\n\n";
    }
    const Folder folder;
    const auto path = folder.write("large.pgn", text);
    const auto source = indexed(path);
    CHECK(column(*source, PgnColumn::white) == names);
    CHECK(source->status().utf8);
    CHECK_FALSE(source->status().windows1252);

    // A saved file keeps its index without another scan, and the index equals a new one.
    auto opened = source->read(4);
    REQUIRE(opened);
    auto edited = opened->text;
    edited.replace(edited.find("Player 4"), 8, "Someone with a longer name");
    source->edit(4, *opened, edited);
    REQUIRE(source->change_value(std::array{PgnColumn::event}, "E7", "Seven"));
    const auto target = folder.file("copy.pgn");
    const auto saved = source->save(target);
    REQUIRE(saved);
    CHECK_FALSE(*saved);
    const auto again = indexed(target);
    for (const auto tag : {PgnColumn::white, PgnColumn::event}) CHECK(column(*source, tag) == column(*again, tag));
    for (std::uint32_t game : {0u, 3u, 4u, 5u, 6u, source->status().games - 1}) CHECK(source->read(game)->text == again->read(game)->text);
    CHECK(source->value(4, PgnColumn::white) == "Someone with a longer name");

    std::stop_source stopped;
    stopped.request_stop();
    CHECK_FALSE(source->scan(stopped.get_token()));
    CHECK_FALSE(source->status().complete);
}

TEST_CASE("Edits keep every other byte of the file")
{
    const Folder folder;
    const std::string first = "\r\n[White \"A\"]\r\n[Black \"B\"]\r\n\r\n1.e4   e5 {caf\xe9}\t1-0   \r\n\r\n\r\n";
    const std::string second = "[White \"A\"]\n[Black \"C\"]\n\n1. d4 *\n\n\n";
    const std::string third = "[White \"D\"]\n\n1. c4 *";
    const auto path = folder.write("games.pgn", first + second + third);
    const auto source = indexed(path);
    REQUIRE(source->status().games == 3);

    auto game = source->read(0);
    REQUIRE(game);
    CHECK(game->text == "[White \"A\"]\n[Black \"B\"]\n\n1.e4   e5 {caf\xc3\xa9}\t1-0");
    const auto original = game->text;
    auto text = original;
    text.insert(text.find("\t1-0"), " {na\xc3\xafve\nline}");
    source->edit(0, *game, text);
    CHECK(source->modified(0));
    CHECK(source->status().modified == 1);
    CHECK(source->read(0)->text == text);
    source->edit(0, *game, original);
    CHECK(source->status().modified == 0);
    CHECK(source->read(0)->bytes == game->file);
    source->edit(0, *game, text);

    // Another program can read the file but not change it.
    CHECK(contents(path) == first + second + third);
    const auto saved = source->save(path);
    REQUIRE(saved);
    CHECK_FALSE(*saved);
    const auto expected = "\r\n[White \"A\"]\r\n[Black \"B\"]\r\n\r\n1.e4   e5 {caf\xe9} {na\xefve\r\nline}\t1-0   \r\n\r\n\r\n" + second + third;
    CHECK(contents(path) == expected);
    CHECK(source->status().modified == 0);
    CHECK(source->read(1)->text == "[White \"A\"]\n[Black \"C\"]\n\n1. d4 *");
    CHECK(std::distance(fs::directory_iterator(path.parent_path()), {}) == 1);

    // A character outside Windows-1252 turns that game into UTF-8.
    game = source->read(0);
    text = game->text;
    text.replace(text.find("A\"]"), 1, "\xc4\x8c" "apek");
    source->edit(0, *game, text);
    CHECK(game->kind == PgnTextKind::utf8);
    CHECK(game->bytes.contains("caf\xc3\xa9"));
    CHECK(source->value(0, PgnColumn::white) == "\xc4\x8c" "apek");
    CHECK(source->read(0)->text == text);

    // Deleting a game removes its blank lines too.
    game = source->read(1);
    source->edit(1, *game, "");
    const auto rescan = source->save(path);
    REQUIRE(rescan);
    CHECK(*rescan);
    CHECK(contents(path).ends_with("1-0   \r\n\r\n\r\n" + third));
    REQUIRE(source->scan());
    CHECK(source->status().games == 2);

    // An edit that holds two games also needs a new scan.
    game = source->read(1);
    source->edit(1, *game, third + "\n\n[White \"New\"]\n\n*");
    CHECK(source->save(path).value());
    REQUIRE(source->scan());
    CHECK(source->value(2, PgnColumn::white) == "New");

    std::stop_source stopped;
    stopped.request_stop();
    const auto before = contents(path);
    CHECK_FALSE(source->save(path, stopped.get_token()));
    CHECK(contents(path) == before);
    CHECK(std::distance(fs::directory_iterator(path.parent_path()), {}) == 1);
    CHECK(source->read(0));
}

TEST_CASE("Tag values change across games and can be undone")
{
    const Folder folder;
    const std::string text = "[White \"Carlsen, M\"]\n[Black \"So\"]\n[Round \"10\"]\n\n*\n\n[White \"So\"]\n[Black \"Carlsen, M\"]\n[Round \"9\"]\n\n*\n\n"
        "[White \"caruana\"]\n[Black \"Carlsen, Magnus\"]\n\n*\n";
    const auto path = folder.write("names.pgn", text);
    const auto source = indexed(path);
    const std::array players{PgnColumn::white, PgnColumn::black};
    const std::array round{PgnColumn::round};
    const auto names = [&] {
        std::vector<std::pair<std::string, std::uint32_t>> result;
        for (const auto& value : source->values(players).value()) result.emplace_back(value.text, value.games);
        return result;
    };
    using Names = decltype(names());
    CHECK(names() == Names{{"Carlsen, M", 2}, {"Carlsen, Magnus", 1}, {"caruana", 1}, {"So", 2}});

    // One of the games is being edited as well.
    auto opened = source->read(1);
    source->edit(1, *opened, opened->text + " {note}");
    CHECK(source->change_value(players, "Carlsen, M", "Carlsen, Magnus").value() == 2);
    CHECK(source->status().modified == 2);
    CHECK(names() == Names{{"Carlsen, Magnus", 3}, {"caruana", 1}, {"So", 2}});
    CHECK(source->read(0)->text.starts_with("[White \"Carlsen, Magnus\"]\n[Black \"So\"]"));
    CHECK(source->read(1)->text.ends_with("[Black \"Carlsen, Magnus\"]\n[Round \"9\"]\n\n* {note}"));
    CHECK(source->change_value(round, std::nullopt, "1").value() == 1);
    CHECK(source->read(2)->text.starts_with("[Round \"1\"]\n[White \"caruana\"]"));
    CHECK(source->change_value(players, "nobody", "x").value() == 0);
    CHECK_FALSE(source->change_value(std::array{PgnColumn::result}, "*", "1-0"));

    CHECK(source->undo_change() == 1);
    CHECK(source->undo_change() == 2);
    CHECK_FALSE(source->can_undo_change());
    CHECK(source->status().modified == 1);
    CHECK(source->read(0)->bytes == source->read(0)->file);
    CHECK(source->read(1)->text.contains("[Black \"Carlsen, M\"]"));
    CHECK(names() == Names{{"Carlsen, M", 2}, {"Carlsen, Magnus", 1}, {"caruana", 1}, {"So", 2}});

    const auto list = [&](PgnListRequest request) { return source->list(request).value(); };
    using Rows = std::vector<std::uint32_t>;
    CHECK(list({}) == Rows{0, 1, 2});
    CHECK(list({.text = "CARLSEN so"}) == Rows{0, 1});
    CHECK(list({.text = "magnus"}) == Rows{2});
    CHECK(list({.text = "nobody"}).empty());
    CHECK(list({.columns = {PgnColumn::black}, .value = "Carlsen, M"}) == Rows{1});
    CHECK(list({.sort = PgnColumn::round}) == Rows{1, 0, 2});
    CHECK(list({.sort = PgnColumn::round, .descending = true}) == Rows{0, 1, 2});
    CHECK(list({.sort = PgnColumn::white, .descending = true}) == Rows{1, 2, 0});
    CHECK(list({.games = Rows{0, 2}, .sort = PgnColumn::white, .descending = true}) == Rows{2, 0});

    REQUIRE(source->change_value(players, "Carlsen, M", "Carlsen, Magnus"));
    const auto saved = source->save(path);
    REQUIRE(saved);
    CHECK_FALSE(*saved);
    auto expected = text;
    for (auto at = expected.find("Carlsen, M\""); at != std::string::npos; at = expected.find("Carlsen, M\"")) expected.replace(at, 10, "Carlsen, Magnus");
    expected.insert(expected.rfind("\n\n[White \"caruana\"]"), " {note}");
    CHECK(contents(path) == expected);
    CHECK(column(*source, PgnColumn::black) == column(*indexed(folder.write("copy.pgn", expected)), PgnColumn::black));
}
