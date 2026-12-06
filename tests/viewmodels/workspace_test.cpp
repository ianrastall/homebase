#include <ocdb/workspace_view_model.hpp>
#include <ocdb/book_view_model.hpp>
#include <ocdb/polyglot_process.hpp>

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    return Catch::Session().run(argc, argv);
}

TEST_CASE("Workspace forwards requests for each main window")
{
    ocdb::WorkspaceViewModel viewModel;
    using Window = ocdb::WorkspaceViewModel::Window;
    const std::vector expected{Window::Databases, Window::Database, Window::Board, Window::EngineTournaments, Window::OpeningBooks};
    std::vector<Window> requests;
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::windowRequested, &viewModel,
        [&requests](Window window) { requests.push_back(window); });

    for (const auto window : expected) {
        viewModel.openWindow(window);
    }

    REQUIRE(requests == expected);
    REQUIRE_FALSE(viewModel.version().isEmpty());
}

TEST_CASE("Configured Windows Polyglot builds a book through the process service")
{
    const auto executable = qEnvironmentVariable("OCDB_TEST_POLYGLOT");
    if (executable.isEmpty()) {
        SKIP("Set OCDB_TEST_POLYGLOT to run the external-tool integration check.");
    }
    QTemporaryDir directory(QStringLiteral("ocdb-polyglot-XXXXXX"));
    REQUIRE(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("Café.pgn"));
    const auto book = directory.filePath(QStringLiteral("book.bin"));
    QFile pgn(path);
    REQUIRE(pgn.open(QIODevice::WriteOnly));
    REQUIRE(pgn.write("[Event \"Smoke\"]\n[Result \"1-0\"]\n\n1. e4 e5 1-0\n\n") > 0);
    pgn.close();

    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    bool ok = false;
    QString message;
    ocdb::services::PolyglotProcess process;
    QObject::connect(&process, &ocdb::services::PolyglotProcess::finished, &loop,
        [&](bool success, const QString& status, const QString&) { ok = success; message = status; loop.quit(); });
    process.build(executable, path, book, 8);
    loop.exec();
    INFO(message.toStdString());
    REQUIRE(ok);
    REQUIRE(QFile::exists(book));

    ocdb::BookViewModel books;
    QList<ocdb::BookMoveRow> moves;
    QObject::connect(&books, &ocdb::BookViewModel::positionReady, &loop,
        [&](const QString&, const QString&, quint64, const QList<ocdb::BookMoveRow>& data) { moves = data; loop.quit(); });
    books.lookup(book, {});
    loop.exec();
    REQUIRE(moves.size() == 1);
    REQUIRE(moves.front().san == QStringLiteral("e4"));

    bool exported = false;
    const auto survey = directory.filePath(QStringLiteral("survey.pgn"));
    QObject::connect(&books, &ocdb::BookViewModel::finished, &loop,
        [&](bool success, const QString&) { exported = success; loop.quit(); });
    books.exportSurvey(book, {}, survey, 8);
    loop.exec();
    REQUIRE(exported);
    QFile surveyFile(survey);
    REQUIRE(surveyFile.open(QIODevice::ReadOnly));
    REQUIRE(surveyFile.readAll().contains("1. e4 {Weight"));
}

TEST_CASE("Workspace imports a PGN off the GUI thread and reports the result")
{
    QTemporaryDir directory(QStringLiteral("ocdb-viewmodel-XXXXXX"));
    REQUIRE(directory.isValid());
    const auto pgnPath = directory.filePath(QStringLiteral("source.pgn"));
    const auto databasePath = directory.filePath(QStringLiteral("Café.ocdb"));
    QFile source(pgnPath);
    REQUIRE(source.open(QIODevice::WriteOnly));
    REQUIRE(source.write("[White \"Clipbase player\"]\n[WhiteElo \"900\"]\n1.e4 e5 *\n\n"
        "[White \"Higher rated\"]\n[WhiteElo \"2100\"]\n1.d4 *\n") > 0);
    source.close();

    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    bool finished = false;
    bool ok = false;
    ocdb::WorkspaceViewModel model;
    QObject::connect(&model, &ocdb::WorkspaceViewModel::importFinished, &loop, [&](bool success, const QString&) {
        finished = true;
        ok = success;
        loop.quit();
    });
    model.importToClipbase(pgnPath, ocdb::WorkspaceViewModel::PgnTextEncoding::utf8);
    REQUIRE(model.importing());
    loop.exec();
    REQUIRE(finished);
    REQUIRE(ok);
    REQUIRE_FALSE(model.importing());
    REQUIRE(model.clipbaseGames() == 2);

    QList<QStringList> rows;
    QString pageError;
    QObject::connect(&model, &ocdb::WorkspaceViewModel::gameTablePageReady, &loop,
        [&](quint64, const QList<QStringList>& result, const QString& error) { rows = result; pageError = error; loop.quit(); });
    model.loadGameTablePage(0);
    loop.exec();
    REQUIRE(rows.size() == 2);
    REQUIRE(rows.front().front() == QStringLiteral("Clipbase player"));

    bool saved = false;
    QObject::connect(&model, &ocdb::WorkspaceViewModel::clipbaseOutputFinished, &loop,
        [&](bool success, const QString&) { saved = success; loop.quit(); });
    model.saveClipbase(databasePath);
    loop.exec();
    REQUIRE(saved);
    REQUIRE(QFile::exists(databasePath + QStringLiteral("/games.idx")));

    QString title;
    QObject::connect(&model, &ocdb::WorkspaceViewModel::gameTableSource, &loop,
        [&](const QString& name, quint64) { title = name; });
    model.openGameDatabase(databasePath);
    loop.exec();
    REQUIRE(pageError.isEmpty());
    REQUIRE(title == QStringLiteral("Café.ocdb"));
    REQUIRE(rows.front().front() == QStringLiteral("Clipbase player"));

    const auto columns = ocdb::WorkspaceViewModel::gameTableColumns();
    const auto elo = std::ranges::find(columns, QStringLiteral("WhiteElo"), &ocdb::GameTableColumn::tag);
    REQUIRE(elo != columns.end());
    const auto index = static_cast<int>(elo - columns.begin());
    model.sortGameTable(index, true);
    loop.exec();
    REQUIRE(pageError.isEmpty());
    REQUIRE(rows.front().front() == QStringLiteral("Higher rated"));
    model.sortGameTable(index, false);
    loop.exec();
    REQUIRE(pageError.isEmpty());
    REQUIRE(rows.front().front() == QStringLiteral("Clipbase player"));

    model.filterGameTable(QStringLiteral(" HIGHER "), {}, {});
    loop.exec();
    REQUIRE(pageError.isEmpty());
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().front() == QStringLiteral("Higher rated"));

    model.importToClipbase(pgnPath, ocdb::WorkspaceViewModel::PgnTextEncoding::utf8);
    loop.exec();
    REQUIRE(model.clipbaseGames() == 4);
    CHECK(title == QStringLiteral("Café.ocdb"));
    model.loadGameTablePage(0);
    loop.exec();
    REQUIRE(pageError.isEmpty());
    REQUIRE(rows.size() == 1);

    model.filterGameTable(QStringLiteral("Clipbase"), {}, {});
    model.cancelGameTableWork();
    loop.exec();
    REQUIRE_FALSE(pageError.isEmpty());
    REQUIRE(rows.size() == 0);
    model.loadGameTablePage(0);
    loop.exec();
    REQUIRE(pageError.isEmpty());
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().front() == QStringLiteral("Higher rated"));

    model.filterGameTable({}, {}, {});
    loop.exec();
    REQUIRE(pageError.isEmpty());
    CHECK(rows.size() == 2);
    model.showClipbase();
    loop.exec();
    REQUIRE(pageError.isEmpty());
    CHECK(title == QStringLiteral("Clipbase"));
    CHECK(rows.size() == 4);
}
