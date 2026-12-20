#include <ocdb/pgn_source_view_model.hpp>

#include <QAbstractItemModel>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

using ocdb::PgnSourceViewModel;

namespace {

// Waits with a timer as well, because some states end without a signal.
void until(auto ready)
{
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] { if (ready()) loop.quit(); });
    poll.start(2);
    QTimer::singleShot(30000, &loop, [&loop] { loop.exit(1); });
    if (!ready()) REQUIRE(loop.exec() == 0);
}

QByteArray contents(const QString& path)
{
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

struct Fixture {
    QTemporaryDir area;
    PgnSourceViewModel model;
    QString path;
    QString message;
    int begin = -1;
    int end = -1;

    explicit Fixture(const QByteArray& pgn) : path(area.filePath(QStringLiteral("games.pgn")))
    {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(pgn);
        file.close();
        QObject::connect(&model, &PgnSourceViewModel::message, &model, [this](const QString& text) { message = text; });
        QObject::connect(&model, &PgnSourceViewModel::selectionRequested, &model, [this](int from, int to) {
            begin = from;
            end = to;
        });
        model.open(path);
        until([this] { return !model.busy() && (model.position() || !model.isOpen()); });
    }

    void open(quint32 game)
    {
        model.openGame(game);
        until([&] { return model.currentGame() == game && model.editable(); });
    }
    void idle()
    {
        until([this] { return !model.busy() && !model.listing() && model.currentRow() >= -1; });
    }
    QString text() const { return model.document()->toPlainText(); }
    QString selected() const { return text().mid(begin, end - begin); }
    QString cell(QAbstractItemModel* table, int row, int column) const { return table->index(row, column).data().toString(); }
    int play(const char* move) { return static_cast<int>(model.playMove((move[1] - '1') * 8 + move[0] - 'a', (move[3] - '1') * 8 + move[2] - 'a')); }
};

const QByteArray games = "[Event \"Cup\"]\n[White \"M\xc3\xbcller\"]\n[Black \"Bob\"]\n[Round \"10\"]\n[Result \"1-0\"]\n\n1.e4 {\xf0\x9f\x99\x82 fine} e5 2.Nf3 1-0\n\n\n"
                         "[Event \"Cup\"]\n[White \"Bob\"]\n[Black \"Ann\"]\n[Round \"9\"]\n[Result \"*\"]\n\n1.d4 *\n\n"
                         "[Event \"Open\"]\n[White \"Ann\"]\n[Black \"Bob\"]\n[Result \"*\"]\n\n1.c4 Kd7 *\n";

}

TEST_CASE("The board and the tags edit the source of a PGN game")
{
    Fixture f(games);
    auto& model = f.model;
    CHECK(model.gameCount() == 3);
    CHECK(model.encoding() == QStringLiteral("UTF-8"));
    CHECK(model.currentGame() == 0);
    CHECK(model.positionText().startsWith(QStringLiteral("Start")));

    // The caret and the board follow each other, also after characters of several bytes.
    const auto e5 = static_cast<int>(f.text().indexOf(QStringLiteral("e5")));
    model.setCaret(e5 + 1);
    CHECK(model.positionText().startsWith(QStringLiteral("1... e5")));
    model.next();
    CHECK(f.selected() == QStringLiteral("Nf3"));
    CHECK_FALSE(model.canGoForward());
    model.first();
    CHECK(model.positionText().startsWith(QStringLiteral("Start")));
    model.next();
    CHECK(f.selected() == QStringLiteral("e4"));
    CHECK(model.comment() == QString::fromUtf8("\xf0\x9f\x99\x82 fine"));

    CHECK(f.play("c7c5") == static_cast<int>(PgnSourceViewModel::MoveResult::played));
    CHECK(f.text().contains(QStringLiteral("e5 (1... c5) 2.Nf3 1-0")));
    CHECK(f.selected() == QStringLiteral("c5"));
    CHECK(f.play("g1f3") == static_cast<int>(PgnSourceViewModel::MoveResult::played));
    CHECK(f.text().contains(QStringLiteral("(1... c5 2. Nf3)")));
    CHECK(f.play("a1a5") == static_cast<int>(PgnSourceViewModel::MoveResult::illegal));
    model.setSymbol(1);
    CHECK(f.text().contains(QStringLiteral("2. Nf3 $1)")));
    CHECK(model.symbol() == 1);
    CHECK(model.setComment(QStringLiteral("a } b")).contains(QStringLiteral("brace")));
    CHECK(model.setComment(QStringLiteral("good")).isEmpty());
    CHECK(f.text().contains(QStringLiteral("2. Nf3 $1 {good})")));
    CHECK(model.modifiedGames() == 1);

    // Every command is one step in the history of the text.
    for (int i = 0; i < 4; ++i) model.document()->undo();
    until([&] { return !model.modified() && !model.currentModified(); });
    CHECK(f.text().toUtf8() == games.left(games.indexOf("\n\n\n")));
    model.document()->redo();
    model.commit();
    CHECK(model.modifiedGames() == 1);
    model.revertGame();
    CHECK(model.modifiedGames() == 0);

    auto* tags = model.tags();
    REQUIRE(tags->rowCount() == 7);
    CHECK(f.cell(tags, 4, 1) == QString::fromUtf8("M\xc3\xbcller"));
    CHECK_FALSE(model.canRemoveTag(1)); // The site is listed because it is in the roster.
    CHECK(tags->setData(tags->index(1, 1), QStringLiteral("Oslo")));
    CHECK(f.text().contains(QStringLiteral("[Event \"Cup\"]\n[Site \"Oslo\"]\n[White")));
    CHECK(f.cell(model.games(), 0, 9) == QStringLiteral("Oslo"));
    CHECK(f.cell(model.games(), 0, 0) == QStringLiteral("1 *"));
    CHECK_FALSE(tags->setData(tags->index(6, 1), QStringLiteral("won")));
    CHECK(f.message.contains(QStringLiteral("1-0, 0-1")));
    CHECK(tags->setData(tags->index(6, 1), QStringLiteral("0-1")));
    CHECK(f.text().endsWith(QStringLiteral("2.Nf3 0-1")));
    model.removeTag(1);
    CHECK_FALSE(f.text().contains(QStringLiteral("Site")));
}

TEST_CASE("A problem in the source marks the board out of date until it is corrected")
{
    Fixture f(games);
    auto& model = f.model;
    f.open(2);
    CHECK(model.problem().contains(QStringLiteral("Kd7")));
    CHECK(model.outOfDate().contains(QStringLiteral("out of date")));
    CHECK(f.begin == f.text().indexOf(QStringLiteral("Kd7")));
    model.setCaret(static_cast<int>(f.text().indexOf(QStringLiteral("c4"))));
    CHECK(model.outOfDate().isEmpty());
    CHECK(f.play("e7e5") == static_cast<int>(PgnSourceViewModel::MoveResult::illegal));
    CHECK_FALSE(model.canAnnotate());

    model.check();
    f.idle();
    REQUIRE(model.problems()->rowCount() == 1);
    CHECK(f.cell(model.problems(), 0, 2) == QStringLiteral("Ann"));

    QTextCursor cursor(model.document());
    const auto at = static_cast<int>(f.text().indexOf(QStringLiteral("Kd7")));
    cursor.setPosition(at);
    cursor.setPosition(at + 3, QTextCursor::KeepAnchor);
    cursor.insertText(QStringLiteral("e5"));
    until([&] { return model.problem().isEmpty(); });
    CHECK(model.problems()->rowCount() == 0);
    model.setCaret(cursor.position());
    CHECK(f.play("g1f3") == static_cast<int>(PgnSourceViewModel::MoveResult::played));

    // Typing that has not been read yet is kept when another game opens.
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral(" {late}"));
    f.open(0);
    f.open(2);
    CHECK(f.text().endsWith(QStringLiteral("* {late}")));
}

TEST_CASE("The list filters and sorts, and tag values change across games")
{
    Fixture f(games);
    auto& model = f.model;
    const auto numbers = [&] {
        QString text;
        for (int row = 0; row < model.games()->rowCount(); ++row) text += f.cell(model.games(), row, 0).left(1);
        return text;
    };
    model.setSort(7, false);
    f.idle();
    CHECK(numbers() == QStringLiteral("213"));
    CHECK(model.currentRow() == 1);
    model.setSort(0, true);
    f.idle();
    CHECK(numbers() == QStringLiteral("321"));
    model.setFilter(QStringLiteral(" cup  ann "));
    f.idle();
    CHECK(numbers() == QStringLiteral("2"));
    CHECK(model.currentRow() == -1);
    CHECK(model.listText() == QStringLiteral("1 of 3 games"));
    model.setFilter({});
    model.setSort(-1, false);
    CHECK(numbers() == QStringLiteral("123"));

    model.setValuesActive(true);
    auto* values = model.values();
    until([&] { return values->rowCount() == 3; });
    CHECK(f.cell(values, 1, 0) == QStringLiteral("Bob"));
    CHECK(f.cell(values, 1, 1) == QStringLiteral("3"));
    model.showValue(PgnSourceViewModel::Values::player, QStringLiteral("Ann"));
    f.idle();
    CHECK(numbers() == QStringLiteral("23"));
    model.clearValueFilter();

    f.open(1);
    model.changeValue(QStringLiteral("Bob"), QStringLiteral("Robert \"Bob\""));
    f.idle();
    until([&] { return model.editable(); });
    CHECK(model.modifiedGames() == 3);
    CHECK(f.text().contains(QStringLiteral("[White \"Robert \\\"Bob\\\"\"]")));
    CHECK(model.canUndoChange());
    model.undoChange();
    f.idle();
    until([&] { return model.editable(); });
    CHECK(model.modifiedGames() == 0);
    CHECK(f.text().contains(QStringLiteral("[White \"Bob\"]")));
}

TEST_CASE("A PGN file is saved in place, saved under another name and reopened")
{
    Fixture f(games);
    auto& model = f.model;
    f.open(1);
    model.next();
    f.play("d7d5");
    model.save();
    f.idle();
    auto expected = games;
    expected.replace("1.d4 *", "1.d4 d5 *");
    CHECK(contents(f.path) == expected);
    CHECK_FALSE(model.modified());
    CHECK(model.currentGame() == 1);
    CHECK(model.document()->isUndoAvailable());
    // Undoing past the save is a new change.
    model.document()->undo();
    model.commit();
    CHECK(model.modifiedGames() == 1);

    const auto copy = f.area.filePath(QStringLiteral("copy.pgn"));
    model.save(copy);
    f.idle();
    CHECK(contents(f.path) == expected);
    CHECK(contents(copy) == games);
    CHECK(model.path() == copy);

    model.deleteGame();
    CHECK(model.modifiedGames() == 1);
    model.save();
    until([&] { return !model.busy() && model.gameCount() == 2 && model.editable(); });
    CHECK(model.currentGame() == 1);
    CHECK(f.text().contains(QStringLiteral("[White \"Ann\"]")));

    model.closeFile();
    CHECK_FALSE(model.isOpen());
    CHECK(model.games()->rowCount() == 0);
    CHECK(model.position() == nullptr);
    CHECK(QFile::remove(copy)); // Nothing holds it.

    model.open(f.area.filePath(QStringLiteral("missing.pgn")));
    f.idle();
    CHECK(f.message.contains(QStringLiteral("Cannot open")));
    CHECK_FALSE(model.isOpen());
}
