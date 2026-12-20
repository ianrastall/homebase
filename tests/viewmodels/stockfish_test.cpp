#include <ocdb/board_analysis_view_model.hpp>
#include <ocdb/game_preview_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <QEventLoop>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

TEST_CASE("Stockfish retargets live MultiPV and saves main-line evaluations and NAGs")
{
    const auto executable = qEnvironmentVariable("OCDB_TEST_STOCKFISH");
    if (executable.isEmpty()) SKIP("Set OCDB_TEST_STOCKFISH to run the real Stockfish integration check.");
    QTemporaryDir area;
    REQUIRE(area.isValid());
    QFile pgn(area.filePath(QStringLiteral("checkmate.pgn")));
    REQUIRE(pgn.open(QIODevice::WriteOnly));
    REQUIRE(pgn.write("[White \"White player\"]\n[Black \"Black player\"]\n[Result \"0-1\"]\n\n"
        "1. f3 {Manual note} $1 (1. e4) e5 2. g4 Qh4# 0-1\n") > 0);
    pgn.close();

    struct TestSettings {
        QSettings::Format previous = QSettings::defaultFormat();
        explicit TestSettings(const QString& path)
        {
            QSettings::setDefaultFormat(QSettings::IniFormat);
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, path);
        }
        ~TestSettings() { QSettings::setDefaultFormat(previous); }
    } settings(area.path());

    const auto await = [](QEventLoop& loop) {
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(14000);
        loop.exec();
        REQUIRE(timeout.isActive());
    };

    ocdb::WorkspaceViewModel workspace;
    auto& board = workspace.boardGame();
    ocdb::BoardAnalysisViewModel analysis(board);
    analysis.setExecutable(executable);
    QObject::connect(&analysis, &ocdb::BoardAnalysisViewModel::saveRequested, &workspace, &ocdb::WorkspaceViewModel::saveBoardGame);
    QEventLoop pages;
    QObject::connect(&workspace, &ocdb::WorkspaceViewModel::gameTablePageReady, &pages, &QEventLoop::quit);
    workspace.importToClipbase(pgn.fileName(), ocdb::WorkspaceViewModel::PgnTextEncoding::utf8);
    await(pages);
    QEventLoop loaded;
    QObject::connect(&board, &ocdb::GamePreviewViewModel::gameChanged, &loaded, [&] {
        if (board.editorReady()) loaded.quit();
    });
    workspace.openGameOnBoard(0);
    await(loaded);

    QEventLoop study;
    QObject::connect(&analysis, &ocdb::BoardAnalysisViewModel::changed, &study, [&] {
        if (analysis.lines().size() == 3 || !analysis.busy()) study.quit();
    });
    analysis.toggleLive();
    await(study);
    INFO(analysis.status().toStdString());
    REQUIRE(analysis.lines().size() == 3);
    CHECK(analysis.lines().front().notation.startsWith(QStringLiteral("1. ")));
    CHECK(analysis.lines().back().rank == 3);
    board.next();
    CHECK(analysis.lines().isEmpty());
    await(study);
    REQUIRE(analysis.lines().size() == 3);
    CHECK(analysis.lines().front().notation.startsWith(QStringLiteral("1... ")));

    QEventLoop finished;
    bool saved = false;
    QObject::connect(&board, &ocdb::GamePreviewViewModel::gameSaved, &finished, [&] { saved = true; finished.quit(); });
    QObject::connect(&analysis, &ocdb::BoardAnalysisViewModel::changed, &finished, [&] {
        if (!analysis.busy()) finished.quit();
    });
    analysis.analyzeGame(7);
    await(finished);
    INFO(analysis.status().toStdString());
    REQUIRE(saved);
    REQUIRE_FALSE(board.modified());
    CHECK(board.annotations().front().text == QStringLiteral("Manual note"));
    CHECK(board.annotations().at(1).nag == 1);
    board.goToPly(3);
    const auto blunderMarks = board.annotations();
    CHECK(std::ranges::find(blunderMarks, 4, &ocdb::BoardAnnotation::nag) != blunderMarks.end());
    REQUIRE(board.savedEvaluation());
    CHECK(board.savedEvaluation()->score.startsWith(QStringLiteral("#-")));
    board.last();
    REQUIRE(board.savedEvaluation());
    CHECK(board.savedEvaluation()->whiteShare == 0);
    board.undo();
    CHECK_FALSE(board.savedEvaluation());
    board.redo();
    CHECK_FALSE(board.modified());
    REQUIRE(board.savedEvaluation());
    CHECK(board.savedEvaluation()->score == QStringLiteral("#-0"));
    await(pages);

    const auto revision = board.editRevision();
    saved = false;
    analysis.analyzeGame(21);
    REQUIRE(analysis.canCancel());
    analysis.cancel();
    await(finished);
    CHECK_FALSE(saved);
    CHECK(board.editRevision() == revision);

    board.clear();
    workspace.openGameOnBoard(0);
    await(loaded);
    CHECK(board.savedEvaluation().has_value());
    board.chooseContinuation(1);
    CHECK(board.moves().value(board.ply()) == QStringLiteral("1. e4"));
    CHECK_FALSE(board.savedEvaluation());
}
