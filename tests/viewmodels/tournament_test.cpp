#include <ocdb/tournament_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <QAbstractItemModel>
#include <QEventLoop>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("Fastchess streams a round robin into standings and imports its games into Clipbase")
{
    const auto fastchess = qEnvironmentVariable("OCDB_TEST_FASTCHESS");
    const auto stockfish = qEnvironmentVariable("OCDB_TEST_STOCKFISH");
    if (fastchess.isEmpty() || stockfish.isEmpty()) SKIP("Set OCDB_TEST_FASTCHESS and OCDB_TEST_STOCKFISH for this integration check.");
    QTemporaryDir area;
    REQUIRE(area.isValid());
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
        timeout.start(30000);
        loop.exec();
        REQUIRE(timeout.isActive());
    };

    ocdb::WorkspaceViewModel workspace;
    ocdb::TournamentViewModel tournament(workspace, nullptr, fastchess, area.filePath(QStringLiteral("runs")));
    ocdb::services::TournamentSetup setup;
    setup.engines = {{QStringLiteral("Échecs A"), stockfish}, {QStringLiteral("Engine \"B\""), stockfish},
        {QStringLiteral("Engine C"), stockfish}};
    setup.concurrency = 2;
    setup.rounds = 1;
    setup.baseMilliseconds = 250;
    setup.incrementMilliseconds = 20;

    bool sawLiveImport = false;
    int openedDatabase = 0;
    QString log;
    QEventLoop done;
    QObject::connect(&tournament, &ocdb::TournamentViewModel::logText, &done, [&](const QString& text) { log += text; });
    QObject::connect(&tournament, &ocdb::TournamentViewModel::changed, &done, [&] {
        if (!tournament.running() && (tournament.imported() == 6 || tournament.completed() != 6 || !tournament.importError().isEmpty())) done.quit();
    });
    QObject::connect(&workspace, &ocdb::WorkspaceViewModel::clipbaseChanged, &done, [&](quint64 games) {
        if (games > 0 && tournament.running()) sawLiveImport = true;
    });
    QObject::connect(&workspace, &ocdb::WorkspaceViewModel::windowRequested, &done, [&](ocdb::WorkspaceViewModel::Window window) {
        if (window == ocdb::WorkspaceViewModel::Window::Database) ++openedDatabase;
    });
    tournament.start(setup);
    REQUIRE(tournament.running());
    await(done);
    INFO(tournament.status().toStdString());
    INFO(tournament.importError().toStdString());
    INFO(log.toStdString());
    REQUIRE(tournament.completed() == 6);
    REQUIRE(tournament.imported() == 6);
    CHECK(sawLiveImport);
    CHECK(openedDatabase == 0);
    CHECK(workspace.clipbaseGames() == 6);
    CHECK(tournament.results()->rowCount() == 6);
    CHECK(tournament.standings()->rowCount() == 3);
    for (int row = 0; row < 3; ++row) CHECK(tournament.standings()->index(row, 2).data().toInt() == 4);
    QFile pgn(tournament.runDirectory() + QStringLiteral("/completed.pgn"));
    REQUIRE(pgn.open(QIODevice::ReadOnly));
    const auto saved = pgn.readAll();
    const auto exported = QString::fromUtf8(saved);
    CHECK(saved.count("[GameId ") == 6);
    CHECK(exported.contains(QStringLiteral("[White \"Échecs A\"]")));
    CHECK(exported.contains(QStringLiteral("[White \"Engine \\\"B\\\"\"]")));

    QEventLoop cancelled;
    QObject::connect(&tournament, &ocdb::TournamentViewModel::changed, &cancelled, [&] {
        if (!tournament.running()) cancelled.quit();
    });
    QObject::connect(&workspace, &ocdb::WorkspaceViewModel::clipbaseChanged, &cancelled, [&](quint64 games) {
        if (games > 6 && tournament.running()) tournament.stop();
    });
    setup.rounds = 20;
    setup.concurrency = 1;
    tournament.start(setup);
    REQUIRE(tournament.running());
    await(cancelled);
    CHECK(workspace.clipbaseGames() > 6);
    CHECK(workspace.clipbaseGames() < 6 + 120);
    CHECK(tournament.status() == QStringLiteral("Tournament stopped"));
}
