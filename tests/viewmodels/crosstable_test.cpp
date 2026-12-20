#include <ocdb/crosstable_view_model.hpp>
#include <ocdb/game_preview_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <chesscore/database.hpp>
#include <chesscore/game_table.hpp>

#include <QAbstractItemModel>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <sstream>

namespace {

void wait(auto& object, auto signal, auto ready)
{
    QEventLoop loop;
    QObject::connect(&object, signal, &loop, [&] { if (ready()) loop.quit(); });
    QTimer::singleShot(30000, &loop, [&loop] { loop.exit(1); });
    if (!ready()) REQUIRE(loop.exec() == 0);
}

QString import(const QTemporaryDir& area, const QString& name, const std::string& text, std::uint64_t games)
{
    const auto path = area.filePath(name);
    std::istringstream pgn(text);
    REQUIRE(chesscore::import_pgn(pgn, path.toStdWString(), chesscore::PgnEncoding::utf8) == games);
    return path;
}

std::string game(const std::string& event, const std::string& white, const std::string& black, const std::string& result, const std::string& round)
{
    return "[Event \"" + event + "\"]\n[White \"" + white + "\"]\n[Black \"" + black + "\"]\n[Round \"" + round + "\"]\n[Result \""
        + result + "\"]\n\n1.e4 " + result + "\n\n";
}

}

TEST_CASE("The crosstable follows the listed games and opens the game behind a result")
{
    using ocdb::CrosstableViewModel;
    using ocdb::WorkspaceViewModel;
    QTemporaryDir area;
    REQUIRE(area.isValid());
    const auto database = import(area, QStringLiteral("cross.ocdb"),
        game("Cup", "Ann", "Bob", "1-0", "1") + game("Other", "Zed", "Yan", "1-0", "1") + game("Cup", "Bob \\\"B\\\", Jr", "Ann", "1/2-1/2", "2")
            + game("Cup", "Bob", "Bob \\\"B\\\", Jr", "0-1", "3") + game("Cup", "Ann", "Bob", "1/2-1/2", "4"), 5);

    WorkspaceViewModel workspace;
    auto& table = workspace.crosstable();
    auto* model = table.model();
    bool busy = true;
    QObject::connect(&workspace, &WorkspaceViewModel::gameTableBusy, &workspace, [&](bool value) { busy = value; });
    const auto settle = [&] { wait(workspace, &WorkspaceViewModel::gameTableBusy, [&] { return !busy; }); };
    const auto built = [&] { wait(table, &CrosstableViewModel::changed, [&] { return !table.busy(); }); };
    workspace.openGameDatabase(database);
    settle();
    // Nothing is built until the tab is shown.
    CHECK(model->rowCount() == 0);
    CHECK_FALSE(table.busy());
    workspace.filterGameTable({}, QStringLiteral("Cup"), {});
    settle();
    table.setActive(true);
    REQUIRE(table.busy());
    built();

    INFO(table.status().toStdString());
    REQUIRE(model->rowCount() == 3);
    REQUIRE(model->columnCount() == 3 + 3 + 2);
    const auto cell = [&](int row, int column) { return model->index(row, column).data().toString(); };
    CHECK(cell(0, 1) == QStringLiteral("Ann"));
    CHECK(cell(0, 2) == QStringLiteral("2"));
    CHECK(cell(0, 3) == QStringLiteral("×"));
    CHECK(cell(0, 4) == QStringLiteral("½"));
    CHECK(cell(0, 5) == QStringLiteral("1½"));
    CHECK(cell(1, 1) == QStringLiteral("Bob \"B\", Jr"));
    CHECK(cell(1, 2) == QStringLiteral("1½"));
    CHECK(cell(2, 2) == QStringLiteral("½"));
    CHECK(cell(2, 3) == QStringLiteral("0½"));
    CHECK(table.status().contains(QStringLiteral("cross.ocdb · Cup: 3 players, 4 games")));
    CHECK(table.status().contains(QStringLiteral("Sonneborn-Berger")));

    CHECK(table.games(0, 0).isEmpty());
    CHECK(table.games(0, 3).isEmpty());
    REQUIRE(table.games(0, 5).size() == 2);
    CHECK(table.games(0, 5)[1].startsWith(QStringLiteral("Round 4: Ann – Bob")));
    auto& board = workspace.boardGame();
    table.openGame(1, 5, 0);
    wait(board, &ocdb::GamePreviewViewModel::gameChanged, [&] { return board.editorReady(); });
    CHECK(board.title() == QStringLiteral("Bob – Bob \"B\", Jr"));

    // Sorting lists the same games, so the table stays.
    int resets = 0;
    QObject::connect(model, &QAbstractItemModel::modelReset, model, [&] { ++resets; });
    workspace.sortGameTable(0, true);
    settle();
    CHECK_FALSE(table.busy());
    CHECK(resets == 0);

    table.setLayout(CrosstableViewModel::Layout::Rounds);
    built();
    REQUIRE(model->columnCount() == 3 + 4 + 2);
    CHECK(cell(0, 3) == QStringLiteral("3w1"));
    CHECK(cell(0, 4) == QStringLiteral("2b½"));
    CHECK(cell(0, 5).isEmpty());
    CHECK(table.tabSeparated().split(u'\n')[1].startsWith(QStringLiteral("1\tAnn\t2\t3w1\t2b½\t\t3w½\t3\t")));
    const auto file = area.filePath(QStringLiteral("table.csv"));
    table.exportCsv(file);
    QFile csv(file);
    REQUIRE(csv.open(QIODevice::ReadOnly));
    CHECK(csv.readAll().contains("\"Bob \"\"B\"\", Jr\""));
    CHECK(table.status().contains(QStringLiteral("Saved the crosstable to table.csv.")));

    workspace.clearGameTableFilters();
    settle();
    built();
    CHECK(model->rowCount() == 5);
    CHECK(table.status().contains(QStringLiteral("Buchholz")));
}

TEST_CASE("Crosstables summarize long matches, count games without rounds and refuse whole databases")
{
    using ocdb::CrosstableViewModel;
    QTemporaryDir area;
    REQUIRE(area.isValid());
    const auto show = [&](CrosstableViewModel& table, const QString& path) {
        const auto sources = std::make_shared<const std::vector<chesscore::GameSource>>(
            std::vector{chesscore::open_game_source(path.toStdWString()).value()});
        table.setGames({sources, nullptr, QStringLiteral("Games")});
        table.setActive(true);
        wait(table, &CrosstableViewModel::changed, [&] { return !table.busy(); });
    };

    std::string match;
    for (int i = 0; i < 10; ++i) match += game("Match", i % 2 ? "Red" : "Blue", i % 2 ? "Blue" : "Red", i == 9 ? "*" : i < 5 ? "1-0" : "1/2-1/2", "?");
    CrosstableViewModel table;
    show(table, import(area, QStringLiteral("match.ocdb"), match, 10));
    REQUIRE(table.model()->rowCount() == 2);
    CHECK(table.model()->index(0, 4).data().toString() == QStringLiteral("5/9"));
    CHECK(table.resultColumns().characters == 3);
    table.setLayout(CrosstableViewModel::Layout::Rounds);
    wait(table, &CrosstableViewModel::changed, [&] { return !table.busy(); });
    CHECK(table.resultColumns().count == 10);
    CHECK(table.model()->index(0, 3).data().toString() == QStringLiteral("2w1"));
    CHECK(table.model()->index(0, 12).data().toString() == QStringLiteral("2b*"));

    std::string many;
    for (int i = 0; i < 1001; ++i) many += game("Open", "W" + std::to_string(i), "B" + std::to_string(i), "1-0", "1");
    show(table, import(area, QStringLiteral("many.ocdb"), many, 1001));
    CHECK(table.model()->rowCount() == 0);
    CHECK(table.status().contains(QStringLiteral("more than 2,000 players")));
}

TEST_CASE("The complete notation lists variations after the move they replace and follows edits")
{
    QTemporaryDir area;
    REQUIRE(area.isValid());
    const auto database = import(area, QStringLiteral("tree.ocdb"),
        "[White \"A\"]\n[Black \"B\"]\n\n{Start} 1.e4 (1.d4 d5 (1...Nf6 2.c4) 2.c4 {Gambit}) (1.c4) 1...e5 $1 2.Nf3 {Attacks} Nc6 (2...d6) *\n", 1);
    const auto source = chesscore::open_game_source(database.toStdWString()).value();
    ocdb::GamePreviewViewModel board;
    CHECK(board.notationSize() == 0);
    CHECK(board.notationIndex() == -1);
    board.loadEditor(source, 0);
    wait(board, &ocdb::GamePreviewViewModel::gameChanged, [&] { return board.editorReady(); });

    const auto text = [&](int first = 0, int count = 1000) {
        QString all;
        for (const auto& move : board.notationMoves(first, count)) {
            if (move.startsLine) all += QStringLiteral("|%1|").arg(move.depth);
            if (!move.before.isEmpty()) all += move.before + u' ';
            all += move.text + u' ';
            if (!move.after.isEmpty()) all += move.after + u' ';
        }
        return all.trimmed();
    };
    const auto full = text();
    INFO(full.toStdString());
    CHECK(full.contains(QStringLiteral("{Start}")));
    CHECK(full.endsWith(QStringLiteral("|0|1. e4 |1|1. d4 d5 |2|1... Nf6 2. c4 |1|2. c4 {Gambit} |1|1. c4 |0|1... e5 ! 2. Nf3 {Attacks} 2... Nc6 |1|2... d6")));
    CHECK(board.notationSize() == 12);
    CHECK(board.notationIndex() == 0);
    // A part that starts inside a line numbers its first move.
    CHECK(text(3, 1) == QStringLiteral("1... d5"));
    CHECK(text(11, 50) == QStringLiteral("|1|2... d6"));
    CHECK(board.notationMoves(12, 5).isEmpty());

    const auto moves = board.notationMoves(0, 12);
    board.openVariation(moves[5].node);
    CHECK(board.notationIndex() == 5);
    CHECK(board.moves().value(board.ply()) == QStringLiteral("2. c4"));
    board.first();
    board.next();
    CHECK(board.notationIndex() == 2);
    board.returnToGame();
    board.first();
    REQUIRE(board.playMove(6, 21) == ocdb::GamePreviewViewModel::MoveResult::played);
    CHECK(board.notationSize() == 13);
    CHECK(text().contains(QStringLiteral("|1|1. Nf3 |0|1... e5")));
    board.undo();
    CHECK(text() == full);

    board.goToPly(2);
    CHECK(board.moves().value(2) == QStringLiteral("1... e5"));
    CHECK(board.notationSymbols(2) == QStringLiteral("!"));
    CHECK(board.notationSymbols(3).isEmpty());
    CHECK(board.notationSymbols(99).isEmpty());
    board.clear();
    CHECK(board.notationSize() == 0);
}
