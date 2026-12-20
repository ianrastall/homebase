#include <ocdb/workspace_view_model.hpp>
#include <ocdb/book_view_model.hpp>
#include <ocdb/game_catalog_view_model.hpp>
#include <ocdb/game_preview_view_model.hpp>
#include <ocdb/opening_tree_view_model.hpp>
#include <ocdb/polyglot_process.hpp>

#include <chesscore/database.hpp>
#include <chesscore/opening_tree.hpp>

#include <QCoreApplication>
#include <QAbstractItemModel>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
#include <sstream>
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
    const std::vector expected{Window::Databases, Window::Database, Window::Board, Window::EngineTournaments, Window::OpeningBooks, Window::PgnTools};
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

    bool openedGamesTab = false;
    QObject::connect(&model, &ocdb::WorkspaceViewModel::gameTableRequested, &loop, [&] { openedGamesTab = true; });
    model.importToClipbase(pgnPath, ocdb::WorkspaceViewModel::PgnTextEncoding::utf8);
    loop.exec();
    REQUIRE(model.clipbaseGames() == 4);
    if (title != QStringLiteral("Clipbase") || rows.size() != 4) loop.exec();
    REQUIRE(pageError.isEmpty());
    CHECK(openedGamesTab);
    CHECK(title == QStringLiteral("Clipbase"));
    REQUIRE(rows.size() == 4);

    model.openGameDatabase(databasePath);
    loop.exec();
    REQUIRE(title == QStringLiteral("Café.ocdb"));
    model.filterGameTable(QStringLiteral("Higher"), {}, {});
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

TEST_CASE("Normalize Player Names uses the bundled list and opens a new database")
{
    QTemporaryDir directory;
    REQUIRE(directory.isValid());
    QFile pgn(directory.filePath(QStringLiteral("source.pgn")));
    REQUIRE(pgn.open(QIODevice::WriteOnly));
    REQUIRE(pgn.write("[White \"Magnus Carlsen\"]\n[Black \"Homebase Test Opponent\"]\n\n1. e4 *\n") > 0);
    pgn.close();

    const auto await = [](QEventLoop& loop) {
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(10000);
        loop.exec();
        REQUIRE(timeout.isActive());
    };
    QEventLoop pages;
    QEventLoop jobs;
    ocdb::WorkspaceViewModel model;
    QList<QStringList> rows;
    QString pageError;
    QObject::connect(&model, &ocdb::WorkspaceViewModel::gameTablePageReady, &pages,
        [&](quint64, const QList<QStringList>& result, const QString& error) {
            rows = result;
            pageError = error;
            pages.quit();
        });
    model.importToClipbase(pgn.fileName(), ocdb::WorkspaceViewModel::PgnTextEncoding::utf8);
    await(pages);
    REQUIRE(pageError.isEmpty());
    REQUIRE(rows.size() == 1);
    REQUIRE(rows.front().front() == QStringLiteral("Magnus Carlsen"));

    bool ok = false;
    QString message;
    QObject::connect(&model, &ocdb::WorkspaceViewModel::clipbaseOutputFinished, &jobs,
        [&](bool success, const QString& status) { ok = success; message = status; jobs.quit(); });
    const auto normalized = directory.filePath(QStringLiteral("Normalized.ocdb"));
    model.normalizePlayerNames(normalized);
    await(jobs);
    INFO(message.toStdString());
    REQUIRE(ok);
    await(pages);
    REQUIRE(pageError.isEmpty());
    REQUIRE(rows.size() == 1);
    const auto columns = ocdb::WorkspaceViewModel::gameTableColumns();
    const auto black = std::ranges::find(columns, QStringLiteral("Black"), &ocdb::GameTableColumn::tag);
    REQUIRE(black != columns.end());
    CHECK(rows.front().front() == QStringLiteral("Carlsen, Magnus"));
    CHECK(rows.front().value(black - columns.begin()) == QStringLiteral("Homebase Test Opponent"));
    CHECK(QFileInfo::exists(normalized + QStringLiteral("/games.idx")));

    model.showClipbase();
    await(pages);
    REQUIRE(pageError.isEmpty());
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().front() == QStringLiteral("Magnus Carlsen"));
}

TEST_CASE("Board navigates and edits variations and can undo after saving")
{
    QTemporaryDir area;
    REQUIRE(area.isValid());
    QFile pgn(area.filePath(QStringLiteral("variation.pgn")));
    REQUIRE(pgn.open(QIODevice::WriteOnly));
    REQUIRE(pgn.write("[White \"Board player\"]\n1.e4 (1.d4 {Queen pawn} d5 (1...Nf6 $10)) e5 *\n\n"
        "[White \"Second game\"]\n1.c4 *\n") > 0);
    pgn.close();

    const auto await = [](QEventLoop& loop) {
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        timer.start(10000);
        loop.exec();
        REQUIRE(timer.isActive());
    };
    ocdb::WorkspaceViewModel workspace;
    auto& board = workspace.boardGame();
    QEventLoop page;
    QObject::connect(&workspace, &ocdb::WorkspaceViewModel::gameTablePageReady, &page, &QEventLoop::quit);
    workspace.importToClipbase(pgn.fileName(), ocdb::WorkspaceViewModel::PgnTextEncoding::utf8);
    await(page);

    QEventLoop position;
    QObject::connect(&board, &ocdb::GamePreviewViewModel::gameChanged, &position, [&] {
        if (board.editorReady()) position.quit();
    });
    workspace.openGameOnBoard(0);
    await(position);
    REQUIRE(board.continuations().size() == 2);
    CHECK_FALSE(board.modified());
    const auto alternatives = board.sideVariations(0);
    REQUIRE(alternatives.size() == 1);
    const auto nested = board.sideVariations(alternatives.front().id);
    REQUIRE(nested.size() == 1);
    board.openVariation(nested.front().id);
    CHECK(board.activeVariationPath() == QList<quint64>{0, alternatives.front().id, nested.front().id});
    CHECK(board.moves().value(board.ply()) == QStringLiteral("1... Nf6"));
    board.openVariation(0);
    board.chooseContinuation(1);
    REQUIRE(board.annotations().size() == 1);
    CHECK(board.annotations().front().text == QStringLiteral("Queen pawn"));
    CHECK(board.canPromote());
    REQUIRE_FALSE(board.setComment(0, QStringLiteral("Broken } comment")));
    REQUIRE(board.setComment(0, QStringLiteral("Queen's pawn")));
    board.setNag(-1, 1);
    REQUIRE(board.annotations().size() == 2);
    board.undo();
    REQUIRE(board.annotations().size() == 1);
    board.redo();
    CHECK(board.annotations().back().nag == 1);
    board.promoteVariation();
    CHECK_FALSE(board.analyzing());
    CHECK(board.canDemote());
    board.demoteVariation();
    CHECK(board.analyzing());
    board.undo();
    CHECK_FALSE(board.analyzing());

    board.chooseContinuation(1);
    CHECK(board.moves().value(board.ply()) == QStringLiteral("1... Nf6"));
    CHECK(board.annotations().front().nag == 10);
    board.deleteLine();
    CHECK(board.continuations().size() == 1);
    board.undo();
    CHECK(board.moves().value(board.ply()) == QStringLiteral("1... Nf6"));
    using Move = ocdb::GamePreviewViewModel::MoveResult;
    CHECK(board.playMove(10, 26) == Move::played);
    CHECK(board.moves().value(board.ply()) == QStringLiteral("2. c4"));

    bool replacementRequested = false;
    QObject::connect(&workspace, &ocdb::WorkspaceViewModel::boardReplacementRequested, &page, [&] {
        replacementRequested = true;
        workspace.resolveBoardReplacement(false);
    });
    workspace.openGameOnBoard(1);
    CHECK(replacementRequested);
    CHECK(board.title().startsWith(QStringLiteral("Board player")));

    QEventLoop save;
    QObject::connect(&board, &ocdb::GamePreviewViewModel::gameSaved, &save, &QEventLoop::quit);
    workspace.saveBoardGame();
    REQUIRE(board.saving());
    await(save);
    CHECK_FALSE(board.modified());
    board.undo();
    CHECK(board.modified());
    board.redo();
    CHECK_FALSE(board.modified());
    await(page);

    board.clear();
    workspace.openGameOnBoard(0);
    await(position);
    CHECK(board.moves().value(1) == QStringLiteral("1. d4"));
    board.next();
    CHECK(board.annotations().front().text == QStringLiteral("Queen's pawn"));
    board.chooseContinuation(1);
    board.next();
    CHECK(board.moves().value(board.ply()) == QStringLiteral("2. c4"));
}

TEST_CASE("Catalog drill-down opens the exact games and previews follow the visible rows")
{
    using Model = ocdb::WorkspaceViewModel;
    using Section = ocdb::GameCatalogViewModel::Section;
    QTemporaryDir area;
    REQUIRE(area.isValid());
    QFile pgn(area.filePath(QStringLiteral("phase3.pgn")));
    REQUIRE(pgn.open(QIODevice::WriteOnly));
    REQUIRE(pgn.write("[Event \"Spring Open\"]\n[Site \"Boston\"]\n[Date \"2024.04.19\"]\n"
        "[White \"Ada\"]\n[Black \"Milo\"]\n1.e4 e5 *\n\n"
        "[Event \"Spring Open\"]\n[Site \"Chicago\"]\n[Date \"2024.04.19\"]\n"
        "[White \"Ada Junior\"]\n[Black \"Milo\"]\n1.d4 d5 *\n\n"
        "[Event \"Spring Open\"]\n[Site \"Boston\"]\n[Date \"2024.04.21\"]\n"
        "[White \"Milo\"]\n[Black \"Ada\"]\n1.c4 *\n") > 0);
    pgn.close();

    const auto await = [](QEventLoop& loop) {
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        timer.start(5000);
        loop.exec();
        REQUIRE(timer.isActive());
    };
    Model workspace;
    auto& catalog = workspace.catalog();
    QEventLoop pages;
    QList<QStringList> rows;
    QString error;
    QObject::connect(&workspace, &Model::gameTablePageReady, &pages,
        [&](quint64, const QList<QStringList>& result, const QString& message) { rows = result; error = message; pages.quit(); });
    workspace.importToClipbase(pgn.fileName(), Model::PgnTextEncoding::utf8);
    await(pages);
    REQUIRE(error.isEmpty());
    REQUIRE(rows.size() == 3);
    CHECK_FALSE(catalog.ready());

    QEventLoop summaries;
    QObject::connect(&catalog, &ocdb::GameCatalogViewModel::stateChanged, &summaries, [&] {
        if (!catalog.busy()) summaries.quit();
    });
    catalog.setActive(true);
    REQUIRE(catalog.busy());
    catalog.cancel();
    REQUIRE_FALSE(catalog.ready());
    catalog.load();
    await(summaries);
    REQUIRE(catalog.ready());
    CHECK(catalog.model(Section::Players)->rowCount() == 3);
    CHECK(catalog.model(Section::Tournaments)->rowCount() == 2);

    catalog.search(Section::Players, QStringLiteral("aDA"));
    await(summaries);
    auto* players = catalog.model(Section::Players);
    REQUIRE(players->rowCount() == 2);
    CHECK(players->data(players->index(0, 0)).toString() == QStringLiteral("Ada"));
    catalog.showGames(Section::Players, 0);
    await(pages);
    REQUIRE(error.isEmpty());
    REQUIRE(rows.size() == 2);
    CHECK(rows.at(1).at(2) == QStringLiteral("Ada"));

    auto& preview = workspace.gamePreview();
    QEventLoop selected;
    QObject::connect(&preview, &ocdb::GamePreviewViewModel::gameChanged, &selected, [&] {
        if (preview.position()) selected.quit();
    });
    workspace.previewGame(0);
    workspace.previewGame(1);
    await(selected);
    CHECK(preview.title() == QStringLiteral("Milo – Ada"));
    REQUIRE(preview.moves().size() == 2);
    preview.next();
    REQUIRE(preview.position());
    CHECK(preview.position()->pieces.at(26) == 'P');

    QEventLoop board;
    auto& boardGame = workspace.boardGame();
    QObject::connect(&boardGame, &ocdb::GamePreviewViewModel::gameChanged, &board, [&] {
        if (boardGame.position()) board.quit();
    });
    workspace.openGameOnBoard(0);
    await(board);
    CHECK(boardGame.title() == QStringLiteral("Ada – Milo"));
    CHECK(preview.ply() == 1);
    CHECK(boardGame.playMove(12, 36) == ocdb::GamePreviewViewModel::MoveResult::illegal);
    CHECK(boardGame.playMove(11, 27) == ocdb::GamePreviewViewModel::MoveResult::played);
    REQUIRE(boardGame.analyzing());
    CHECK(boardGame.moves().back() == QStringLiteral("1. d4"));
    CHECK(boardGame.position()->pieces.at(27) == 'P');
    boardGame.returnToGame();
    REQUIRE_FALSE(boardGame.analyzing());
    CHECK(boardGame.moves().at(1) == QStringLiteral("1. e4"));

    catalog.search(Section::Tournaments, QStringLiteral("chicago"));
    await(summaries);
    REQUIRE(catalog.model(Section::Tournaments)->rowCount() == 1);
    catalog.showGames(Section::Tournaments, 0);
    await(pages);
    REQUIRE(error.isEmpty());
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().front() == QStringLiteral("Ada Junior"));
    CHECK_FALSE(preview.position());
    CHECK(boardGame.position());

    workspace.clearGameTableFilters();
    await(pages);
    CHECK(rows.size() == 3);
}

TEST_CASE("Deleting the open database switches to Clipbase and recycles the saved folder")
{
    using Model = ocdb::WorkspaceViewModel;
    QTemporaryDir area(QStringLiteral("homebase-trash-test-XXXXXX"));
    REQUIRE(area.isValid());
    QFile pgn(area.filePath(QStringLiteral("scratch.pgn")));
    REQUIRE(pgn.open(QIODevice::WriteOnly));
    REQUIRE(pgn.write("[White \"Disposable\"]\n1.e4 *\n") > 0);
    pgn.close();
    const auto database = area.filePath(QStringLiteral("discard.ocdb"));
    const auto await = [](QEventLoop& loop) {
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        timer.start(5000);
        loop.exec();
        REQUIRE(timer.isActive());
    };
    Model workspace;
    QEventLoop imported;
    bool ok = false;
    QObject::connect(&workspace, &Model::importFinished, &imported, [&](bool success, const QString&) { ok = success; imported.quit(); });
    workspace.importPgn(pgn.fileName(), database, Model::PgnTextEncoding::utf8);
    await(imported);
    REQUIRE(ok);

    QEventLoop finished;
    QString error;
    QString removed;
    QObject::connect(&workspace, &Model::clipbaseOutputFinished, &finished,
        [&](bool success, const QString& message) { ok = success; error = message; finished.quit(); });
    QObject::connect(&workspace, &Model::databaseRemoved, &finished, [&](const QString& path) { removed = path; });
    workspace.deleteDatabase(area.path());
    await(finished);
    CHECK_FALSE(ok);
    CHECK(QFile::exists(pgn.fileName()));
    CHECK(removed.isEmpty());

    if (!QFile::supportsMoveToTrash()) SKIP("The test volume has no Recycle Bin support.");
    QEventLoop page;
    QString title;
    QString pageError;
    QObject::connect(&workspace, &Model::gameTableSource, &page, [&](const QString& name, quint64) { title = name; });
    QObject::connect(&workspace, &Model::gameTablePageReady, &page,
        [&](quint64, const QList<QStringList>&, const QString& message) { pageError = message; page.quit(); });
    workspace.openGameDatabase(database);
    await(page);
    REQUIRE(pageError.isEmpty());
    REQUIRE(title == QStringLiteral("discard.ocdb"));

    workspace.deleteDatabase(database);
    await(finished);
    INFO(error.toStdString());
    CHECK(ok);
    CHECK_FALSE(QFile::exists(database));
    CHECK(removed == QFileInfo(database).absoluteFilePath());
    if (title != QStringLiteral("Clipbase") && pageError.isEmpty()) await(page);
    CHECK(pageError.isEmpty());
    CHECK(title == QStringLiteral("Clipbase"));
}

TEST_CASE("Workspace checks, compacts and copies a saved database")
{
    using Model = ocdb::WorkspaceViewModel;
    QTemporaryDir area(QStringLiteral("ocdb-maintain-XXXXXX"));
    REQUIRE(area.isValid());
    const auto database = QFileInfo(area.filePath(QStringLiteral("games.ocdb"))).absoluteFilePath();
    std::istringstream input("[White \"A\"]\n1.e4 e5 1-0\n\n[White \"B\"]\n1.d4 d5 *\n\n[White \"C\"]\n1.c4 *\n");
    REQUIRE(chesscore::import_pgn(input, std::filesystem::path(database.toStdWString())) == 3);

    Model workspace;
    auto& board = workspace.boardGame();
    QStringList messages;
    bool ok = false;
    std::optional<ocdb::DatabaseReport> report;
    int pages = 0;
    QObject::connect(&workspace, &Model::clipbaseOutputFinished, &workspace, [&](bool success, const QString& text) { ok = success; messages << text; });
    QObject::connect(&workspace, &Model::databaseReported, &workspace, [&](const ocdb::DatabaseReport& value) { report = value; });
    QObject::connect(&workspace, &Model::gameTablePageReady, &workspace, [&] { ++pages; });
    const auto waitFor = [&](auto done) {
        QEventLoop loop;
        QTimer check;
        QObject::connect(&check, &QTimer::timeout, &loop, [&] { if (done()) loop.quit(); });
        check.start(5);
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        if (!done()) loop.exec();
        INFO(messages.join(u'\n').toStdString());
        REQUIRE(done());
    };
    const auto finished = [&](qsizetype count) { return [&, count] { return messages.size() == count && !workspace.importing(); }; };

    workspace.openGameDatabase(database);
    waitFor([&] { return pages == 1; });
    workspace.openGameOnBoard(1);
    waitFor([&] { return board.editorReady(); });
    board.last();
    REQUIRE(board.setComment(-1, QStringLiteral("Edited")));
    workspace.saveBoardGame();
    waitFor([&] { return pages == 2 && !board.saving() && !board.modified(); });

    workspace.checkDatabase(database);
    waitFor(finished(1));
    REQUIRE(ok);
    REQUIRE(report);
    CHECK(report->problems.isEmpty());
    CHECK(report->summary.contains(QStringLiteral("1 edited games")));

    REQUIRE(board.setComment(-1, QStringLiteral("Second")));
    workspace.compactDatabase(database);
    QString status;
    QObject::connect(&board, &ocdb::GamePreviewViewModel::saveStatus, &workspace, [&](const QString& text) { status = text; });
    workspace.saveBoardGame();
    CHECK(status.startsWith(QStringLiteral("Wait until")));
    waitFor(finished(2));
    CHECK(ok);
    CHECK(messages.back().startsWith(QStringLiteral("Merged 1")));
    CHECK_FALSE(QFileInfo::exists(database + QStringLiteral("/edits")));
    CHECK(board.modified());
    workspace.saveBoardGame();
    waitFor([&] { return !board.saving() && !board.modified(); });
    CHECK(QFileInfo::exists(database + QStringLiteral("/edits/1.bin")));

    QFile moves(database + QStringLiteral("/moves.dat"));
    REQUIRE(moves.open(QIODevice::ReadWrite));
    REQUIRE(moves.write("\xff\xff\xff\xff") == 4);
    moves.close();
    workspace.checkDatabase(database);
    waitFor(finished(3));
    CHECK(ok);
    REQUIRE_FALSE(report->problems.isEmpty());
    CHECK(std::ranges::any_of(report->problems, [](const auto& problem) { return problem.game == 1; }));
    const auto copy = area.filePath(QStringLiteral("copy.ocdb"));
    workspace.copyReadableGames(database, copy);
    waitFor(finished(4));
    CHECK(ok);
    CHECK(messages.back().contains(QStringLiteral("Copied 2 games")));
    // A damaged database does not open, but the list has to show it, so that it can be checked.
    QString listed;
    QString failure;
    QObject::connect(&workspace, &Model::databaseReady, &workspace, [&](const QString& path) { listed = path; });
    QObject::connect(&workspace, &Model::gameTablePageReady, &workspace, [&](quint64, const QList<QStringList>&, const QString& error) { failure = error; });
    workspace.openGameDatabase(database);
    waitFor([&] { return !failure.isEmpty(); });
    CHECK(listed == database);
    CHECK(failure.contains(QStringLiteral("Check Database")));
    CHECK(chesscore::open_game_source(std::filesystem::path(copy.toStdWString()))->games == 2);
    workspace.copyReadableGames(database, copy);
    waitFor(finished(5));
    CHECK_FALSE(ok);
}

TEST_CASE("Opening Tree follows the Board, shows matching Clipbase games and invalidates saved positions")
{
    using Workspace = ocdb::WorkspaceViewModel;
    QTemporaryDir directory;
    REQUIRE(directory.isValid());
    QFile pgn(directory.filePath(QStringLiteral("tree.pgn")));
    REQUIRE(pgn.open(QIODevice::WriteOnly));
    REQUIRE(pgn.write("[White \"Alice\"]\n1.e4 c5 1-0\n\n[White \"Bob\"]\n1.e4 e5 0-1\n\n[White \"Eve\"]\n1.d4 *\n") > 0);
    pgn.close();
    Workspace workspace;
    auto& board = workspace.boardGame();
    auto& tree = workspace.openingTree();
    int pages = 0;
    int gameCount = 0;
    QString failure;
    QObject::connect(&workspace, &Workspace::gameTablePageReady, &workspace,
        [&](quint64, const QList<QStringList>& rows, const QString& error) {
            ++pages;
            gameCount = static_cast<int>(rows.size());
            failure = error;
        });
    const auto waitFor = [&](auto done) {
        QEventLoop loop;
        QTimer check;
        QObject::connect(&check, &QTimer::timeout, &loop, [&] { if (done()) loop.quit(); });
        check.start(10);
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        if (!done()) loop.exec();
        INFO(tree.status().toStdString());
        REQUIRE(done());
        REQUIRE(failure.isEmpty());
    };
    workspace.importToClipbase(pgn.fileName(), Workspace::PgnTextEncoding::utf8);
    waitFor([&] { return pages == 1; });
    workspace.openGameOnBoard(0);
    waitFor([&] { return board.editorReady(); });
    CHECK_FALSE(tree.busy());
    tree.setActive(true);
    REQUIRE(tree.busy());
    tree.cancel();
    CHECK_FALSE(tree.ready());
    CHECK_FALSE(tree.busy());
    tree.refresh();
    waitFor([&] { return tree.ready(); });
    CHECK(tree.matches() == 3);
    REQUIRE(tree.rows().size() == 2);
    CHECK(tree.rows()[0][0] == QStringLiteral("e4"));
    CHECK(tree.rows()[1][2] == QStringLiteral("—"));
    tree.play(0);
    CHECK(board.ply() == 1);
    CHECK_FALSE(board.modified());
    waitFor([&] { return tree.ready(); });
    CHECK(tree.matches() == 2);
    tree.showGames();
    waitFor([&] { return pages == 2; });
    CHECK(gameCount == 2);
    workspace.previewGame(1);
    waitFor([&] { return workspace.gamePreview().position() != nullptr; });
    CHECK(workspace.gamePreview().ply() == 1);
    workspace.openGameOnBoard(1);
    waitFor([&] { return board.editorReady(); });
    CHECK(board.ply() == 1);
    workspace.openGameOnBoard(0);
    waitFor([&] { return board.editorReady(); });
    CHECK(board.ply() == 1);
    workspace.filterGameTable(QStringLiteral("Alice"), {}, {});
    waitFor([&] { return pages == 3; });
    CHECK(gameCount == 1);
    workspace.clearGameTableFilters();
    waitFor([&] { return pages == 4; });
    CHECK(gameCount == 3);
    board.first();
    CHECK(tree.ready()); // Cache hit.
    tree.play(1);
    REQUIRE(board.modified());
    board.promoteVariation();
    workspace.saveBoardGame();
    waitFor([&] { return pages >= 5 && !board.saving() && tree.ready(); });
    CHECK(tree.matches() == 2);
    board.first();
    waitFor([&] { return tree.ready(); });
    CHECK(tree.rows().at(0).at(0) == QStringLiteral("d4"));
    tree.setActive(false);
    board.next();
    CHECK_FALSE(tree.busy());
    CHECK_FALSE(tree.ready());
}

TEST_CASE("Opening Tree saves its position index in the database and finds games edited afterwards")
{
    using Workspace = ocdb::WorkspaceViewModel;
    QTemporaryDir directory;
    REQUIRE(directory.isValid());
    const auto database = directory.filePath(QStringLiteral("large.ocdb"));
    std::string pgn;
    for (std::uint64_t i = 0; i < chesscore::PositionIndex::min_source_games; ++i) pgn += "[Event \"A\"]\n1.e4 e5 1-0\n\n";
    std::istringstream input(std::move(pgn));
    REQUIRE(chesscore::import_pgn(input, std::filesystem::path(database.toStdWString())));
    Workspace workspace;
    auto& board = workspace.boardGame();
    auto& tree = workspace.openingTree();
    int pages = 0;
    QObject::connect(&workspace, &Workspace::gameTablePageReady, &workspace,
        [&](quint64, const QList<QStringList>&, const QString& error) { if (error.isEmpty()) ++pages; });
    const auto waitFor = [&](auto done) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < 20000) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        INFO(tree.status().toStdString());
        REQUIRE(done());
    };
    workspace.openGameDatabase(database);
    waitFor([&] { return pages == 1; });
    workspace.openGameOnBoard(0);
    waitFor([&] { return board.editorReady(); });
    tree.setActive(true);
    waitFor([&] { return tree.ready(); });
    CHECK(tree.matches() == chesscore::PositionIndex::min_source_games);
    const QFileInfo index(database + QStringLiteral("/positions.idx"));
    REQUIRE(index.exists());
    const auto written = index.lastModified();
    board.playMove(11, 27);
    REQUIRE(board.modified());
    board.promoteVariation();
    workspace.saveBoardGame();
    waitFor([&] { return !board.saving() && !board.modified() && tree.ready() && tree.matches() == 1; });
    CHECK(QFileInfo(index.filePath()).lastModified() == written);
    tree.setActive(false);
}
