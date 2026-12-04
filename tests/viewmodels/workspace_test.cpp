#include <ocdb/workspace_view_model.hpp>

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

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
    const std::vector expected{Window::Databases, Window::Database, Window::Board, Window::EngineTournaments};
    std::vector<Window> requests;
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::windowRequested, &viewModel,
        [&requests](Window window) { requests.push_back(window); });

    for (const auto window : expected) {
        viewModel.openWindow(window);
    }

    REQUIRE(requests == expected);
    REQUIRE_FALSE(viewModel.version().isEmpty());
}

TEST_CASE("Workspace imports a PGN off the GUI thread and reports the result")
{
    QTemporaryDir directory(QStringLiteral("ocdb-viewmodel-XXXXXX"));
    REQUIRE(directory.isValid());
    const auto pgnPath = directory.filePath(QStringLiteral("source.pgn"));
    const auto databasePath = directory.filePath(QStringLiteral("Café.ocdb"));
    QFile source(pgnPath);
    REQUIRE(source.open(QIODevice::WriteOnly));
    REQUIRE(source.write("1.e4 e5 *\n") == 10);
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
    model.importPgn(pgnPath, databasePath, ocdb::WorkspaceViewModel::PgnTextEncoding::utf8);
    REQUIRE(model.importing());
    loop.exec();
    REQUIRE(finished);
    REQUIRE(ok);
    REQUIRE_FALSE(model.importing());
    REQUIRE(QFile::exists(databasePath + QStringLiteral("/games.idx")));
}
