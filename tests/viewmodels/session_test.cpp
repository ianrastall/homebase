#include <ocdb/game_preview_view_model.hpp>
#include <ocdb/pgn_source_view_model.hpp>
#include <ocdb/session_store.hpp>
#include <ocdb/staging_folder.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <chesscore/database.hpp>
#include <chesscore/game_editor.hpp>

#include <QAbstractItemModel>
#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <sstream>

namespace {

using Workspace = ocdb::WorkspaceViewModel;
using Source = ocdb::PgnSourceViewModel;

template <typename Done>
bool waitFor(Done done)
{
    QEventLoop loop;
    QTimer check;
    QObject::connect(&check, &QTimer::timeout, &loop, [&] { if (done()) loop.quit(); });
    check.start(5);
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    if (!done()) loop.exec();
    return done();
}

struct Area {
    QTemporaryDir folder{QStringLiteral("ocdb-session-XXXXXX")};
    QString root = QFileInfo(folder.filePath(QStringLiteral("sessions"))).absoluteFilePath();

    QString write(const QString& name, const QByteArray& bytes) const
    {
        QFile file(folder.filePath(name));
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(bytes) == bytes.size());
        return QFileInfo(file).absoluteFilePath();
    }
    [[nodiscard]] QStringList sessions() const { return QDir(root).entryList({QStringLiteral("session-*")}, QDir::Dirs); }
};

// A window that shows a PGN file, as the app connects it.
struct Session {
    explicit Session(const Area& area) : workspace(nullptr, area.root), source(nullptr, &workspace.session())
    {
        QObject::connect(&workspace, &Workspace::pgnSourceRestoreRequested, &source, &Source::restoreUnsaved);
        QObject::connect(&workspace, &Workspace::clipbaseOutputFinished, &workspace, [this](bool, const QString& text) { message = text; });
        QObject::connect(&source, &Source::recovered, &workspace, [this](const QString& text) { recovered = text; });
        QObject::connect(&source, &Source::message, &workspace, [this](const QString& text) { message = text; });
    }

    void find()
    {
        workspace.session().findEarlier();
        workspace.session().flush();
        QCoreApplication::processEvents();
    }

    Workspace workspace;
    Source source;
    QString message;
    QString recovered;
};

const QByteArray games = "[White \"Alice\"]\n[Black \"Bob\"]\n\n1. e4 e5 1-0\n\n[White \"Carol\"]\n[Black \"Bob\"]\n\n1. d4 d5 *\n\n[White \"Eve\"]\n\n1. c4 *\n";

void importClipbase(Session& session, const QString& pgn)
{
    const auto before = session.workspace.clipbaseGames();
    session.workspace.importToClipbase(pgn, Workspace::PgnTextEncoding::utf8);
    REQUIRE(waitFor([&] { return session.workspace.clipbaseGames() > before && !session.workspace.importing(); }));
}

void type(Source& source, int game, const QString& text)
{
    source.openGame(static_cast<quint32>(game));
    REQUIRE(waitFor([&] { return source.currentGame() == game && source.editable(); }));
    QTextCursor cursor(source.document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(text);
    source.commit();
}

QString text(Source& source, int game)
{
    source.openGame(static_cast<quint32>(game));
    REQUIRE(waitFor([&] { return source.currentGame() == game && source.editable(); }));
    return source.document()->toPlainText();
}

}

TEST_CASE("A session that did not close offers its Clipbase and its Board again")
{
    Area area;
    const auto pgn = area.write(QStringLiteral("games.pgn"), games);
    {
        Session session(area);
        importClipbase(session, pgn);
        importClipbase(session, pgn);
        auto& board = session.workspace.boardGame();
        REQUIRE(waitFor([&] { session.workspace.openGameOnBoard(4); return board.editorReady(); }));
        board.last();
        REQUIRE(board.setComment(-1, QStringLiteral("Not saved")));
        // The copy is made without a call. Only the folder has to stay.
        REQUIRE(waitFor([&] { session.workspace.session().flush(); return QFile::exists(session.workspace.session().filePath(QStringLiteral("board.bin"))); }));
        session.workspace.session().setKept(true);

        Session other(area);
        other.find();
        CHECK(other.workspace.earlierSession().isEmpty()); // It is still running.
    }
    REQUIRE(area.sessions().size() == 1);
    for (int round = 0; round < 3; ++round) { // Each session ends like the first and restores the one before.
        INFO(round);
        Session session(area);
        auto& board = session.workspace.boardGame();
        session.find();
        INFO(session.workspace.earlierSession().toStdString());
        REQUIRE(session.workspace.earlierSession().contains(QStringLiteral("6 Clipbase games")));
        REQUIRE(session.workspace.earlierSession().contains(QStringLiteral("Carol")));
        // The views ask for the position on every signal.
        QObject::connect(&board, &ocdb::GamePreviewViewModel::editorChanged, &session.workspace, [&] { if (board.editorReady()) (void)board.enginePosition(); });
        session.workspace.restoreEarlierSession();
        CHECK(session.workspace.earlierSession().isEmpty());
        CHECK(session.workspace.clipbaseGames() == 6);
        REQUIRE(waitFor([&] { return board.editorReady(); }));
        CHECK(board.modified());
        board.last();
        REQUIRE(board.annotations().size() == 1);
        CHECK(board.annotations().front().text == QStringLiteral("Not saved"));
        if (round < 2) {
            session.workspace.keepSession();
            continue;
        }
        session.workspace.saveBoardGame();
        REQUIRE(waitFor([&] { return !board.saving() && !board.modified(); }));
        REQUIRE(waitFor([&] { session.workspace.session().flush(); return !QFile::exists(session.workspace.session().filePath(QStringLiteral("board.bin"))); }));
    }
    CHECK(area.sessions().isEmpty());
}

TEST_CASE("An unsaved Board game whose original has changed goes to Clipbase")
{
    Area area;
    const auto database = QFileInfo(area.folder.filePath(QStringLiteral("games.ocdb"))).absoluteFilePath();
    const std::filesystem::path path(database.toStdWString());
    std::istringstream input(games.toStdString());
    REQUIRE(chesscore::import_pgn(input, path) == 3);
    const auto source = *chesscore::open_game_source(path);
    {
        Session session(area);
        auto& board = session.workspace.boardGame();
        session.workspace.openGameOnBoard(source, 1);
        REQUIRE(waitFor([&] { return board.editorReady(); }));
        REQUIRE(board.setComment(-1, QStringLiteral("Mine")));
        session.workspace.keepSession();
    }
    const auto editor = *chesscore::open_game_editor(source, 1);
    editor->set_annotations(1, {}, {{chesscore::MoveAnnotation::Kind::comment, "Theirs"}});
    REQUIRE(editor->save());

    Session session(area);
    auto& board = session.workspace.boardGame();
    session.find();
    session.workspace.restoreEarlierSession();
    REQUIRE(waitFor([&] { return session.workspace.clipbaseGames() == 1 && !session.workspace.importing(); }));
    CHECK(session.message.contains(QStringLiteral("has changed in its database")));
    CHECK_FALSE(board.editorReady());
    REQUIRE(waitFor([&] { session.workspace.openGameOnBoard(0); return board.editorReady(); }));
    CHECK(board.annotations().front().text == QStringLiteral("Mine"));
}

TEST_CASE("Discarding an earlier session deletes it, and empty ones are not offered")
{
    Area area;
    const auto pgn = area.write(QStringLiteral("games.pgn"), games);
    {
        Session session(area);
        session.workspace.keepSession();
    }
    {
        Session session(area);
        session.find();
        CHECK(session.workspace.earlierSession().isEmpty());
        CHECK(area.sessions().size() == 1);
        importClipbase(session, pgn);
        session.workspace.keepSession();
    }
    Session session(area);
    session.find();
    REQUIRE_FALSE(session.workspace.earlierSession().isEmpty());
    session.workspace.discardEarlierSession();
    session.workspace.session().flush();
    CHECK(session.workspace.earlierSession().isEmpty());
    CHECK(area.sessions().size() == 1);
}

TEST_CASE("Unsaved changes in a PGN file are restored, or written to a new file when it has changed")
{
    Area area;
    const auto pgn = area.write(QStringLiteral("games.pgn"), games);
    QStringList expected;
    {
        Session session(area);
        auto& source = session.source;
        source.open(pgn);
        REQUIRE(waitFor([&] { return !source.busy() && source.currentGame() == 0; }));
        type(source, 0, QStringLiteral(" {First}"));
        type(source, 0, QStringLiteral(" {é}"));
        source.setValues(Source::Values::player, {});
        source.changeValue(QStringLiteral("Bob"), QStringLiteral("Robert"));
        REQUIRE(waitFor([&] { return !source.busy() && source.modifiedGames() == 2; }));
        type(source, 0, QStringLiteral(" {After}"));
        source.changeValue(QStringLiteral("Eve"), QStringLiteral("Eva"));
        REQUIRE(waitFor([&] { return !source.busy() && source.modifiedGames() == 3; }));
        source.undoChange();
        REQUIRE(waitFor([&] { return !source.busy() && source.modifiedGames() == 2; }));
        for (int game = 0; game < 3; ++game) expected << text(source, game);
        session.workspace.keepSession();
    }
    {
        Session session(area);
        auto& source = session.source;
        session.find();
        REQUIRE(session.workspace.earlierSession().contains(QStringLiteral("changes to games.pgn")));
        session.workspace.restoreEarlierSession();
        CHECK(source.restoring());
        REQUIRE(waitFor([&] { return !source.busy() && !source.restoring() && source.editable(); }));
        CHECK(source.modifiedGames() == 2);
        for (int game = 0; game < 3; ++game) CHECK(text(source, game) == expected[game]);
        CHECK(source.canUndoChange());
        type(source, 2, QStringLiteral(" {Third}"));
        expected[2] = text(source, 2);
        session.workspace.keepSession();
    }
    area.write(QStringLiteral("games.pgn"), "[White \"New\"]\n\n1. f4 *\n\n" + games);
    Session session(area);
    auto& source = session.source;
    session.find();
    session.workspace.restoreEarlierSession();
    REQUIRE(waitFor([&] { return !session.recovered.isEmpty() && !source.busy() && source.currentGame() == 0 && source.editable(); }));
    CHECK(source.path().contains(QStringLiteral("/recovered/games ")));
    CHECK(source.gameCount() == 2);
    CHECK(text(source, 0).trimmed() == expected[0].trimmed());
    CHECK(text(source, 1).trimmed() == expected[2].trimmed());
    QFile original(pgn);
    REQUIRE(original.open(QIODevice::ReadOnly));
    CHECK(original.readAll().startsWith("[White \"New\"]"));
    source.closeFile();
    session.workspace.session().flush();
    CHECK_FALSE(QFile::exists(session.workspace.session().filePath(QStringLiteral("source.bin"))));
}

TEST_CASE("A new staging folder deletes those of jobs that ended early")
{
    QTemporaryDir area;
    const auto output = area.filePath(QStringLiteral("out.pgn"));
    const auto prefix = QStringLiteral(".homebase-pgn-");
    const QDir directory(area.path());
    REQUIRE(directory.mkpath(prefix + QStringLiteral("aaaaaa/output")));
    REQUIRE(directory.mkpath(prefix + QStringLiteral("notes of mine")));
    {
        const ocdb::services::StagingFolder first(output, prefix);
        REQUIRE(first.isValid());
        CHECK_FALSE(directory.exists(prefix + QStringLiteral("aaaaaa")));
        const ocdb::services::StagingFolder second(output, prefix);
        CHECK(QFileInfo::exists(first.path()));
        CHECK(QFileInfo::exists(second.path()));
    }
    CHECK(directory.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot) == QStringList{prefix + QStringLiteral("notes of mine")});
}
