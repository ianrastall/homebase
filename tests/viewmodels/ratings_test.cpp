#include <ocdb/ratings_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <chesscore/database.hpp>
#include <chesscore/game_table.hpp>

#include <QAbstractItemModel>
#include <QEventLoop>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <random>
#include <sstream>

using ocdb::RatingsViewModel;

TEST_CASE("Ordo rates the games that the Games tab lists and reports the players it leaves out")
{
    const auto executable = qEnvironmentVariable("OCDB_TEST_ORDO");
    if (executable.isEmpty()) SKIP("Set OCDB_TEST_ORDO for this integration check.");
    QTemporaryDir area;
    REQUIRE(area.isValid());

    // A known order of strength. Quotes, commas and non-ASCII letters in names must survive.
    const std::array<std::string, 3> names{"M\xc3\xbcller, Karl", "Smith \\\"Ace\\\"", "Ion\xc8\x9b"};
    std::mt19937 random(3);
    std::string text;
    const auto add = [&](const std::string& event, const std::string& white, const std::string& black, const std::string& result) {
        text += "[Event \"" + event + "\"]\n[White \"" + white + "\"]\n[Black \"" + black + "\"]\n[Result \"" + result + "\"]\n\n1.e4 " + result + "\n\n";
    };
    for (int i = 0; i < 300; ++i) {
        const auto white = random() % 3, black = (white + 1 + random() % 2) % 3;
        const auto roll = random() % 10;
        const bool stronger = white < black;
        add("League", names[white], names[black], roll < 6 ? (stronger ? "1-0" : "0-1") : roll < 8 ? "1/2-1/2" : (stronger ? "0-1" : "1-0"));
    }
    add("League", "Unbeaten", names[0], "1-0");
    add("League", names[0], names[1], "*");
    add("Other", "One", "Two", "1/2-1/2");
    const auto database = area.filePath(QString::fromUtf8("Лига.ocdb"));
    std::istringstream pgn(text);
    REQUIRE(chesscore::import_pgn(pgn, database.toStdWString(), chesscore::PgnEncoding::utf8) == 303);

    struct TestSettings {
        QSettings::Format previous = QSettings::defaultFormat();
        explicit TestSettings(const QString& path)
        {
            QSettings::setDefaultFormat(QSettings::IniFormat);
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, path);
        }
        ~TestSettings() { QSettings::setDefaultFormat(previous); }
    } settings(area.path());
    ocdb::WorkspaceViewModel workspace;
    auto& ratings = workspace.ratings();
    ratings.setExecutable(executable);
    RatingsViewModel direct(nullptr, executable);
    CHECK(direct.executable() == executable);
    const auto wait = [](auto& object, auto signal, auto ready) {
        QEventLoop loop;
        QObject::connect(&object, signal, &loop, [&] { if (ready()) loop.quit(); });
        QTimer::singleShot(30000, &loop, [&loop] { loop.exit(1); });
        if (!ready()) REQUIRE(loop.exec() == 0);
    };
    bool tableBusy = true;
    QObject::connect(&workspace, &ocdb::WorkspaceViewModel::gameTableBusy, &workspace, [&](bool busy) { tableBusy = busy; });
    workspace.openGameDatabase(database);
    wait(workspace, &ocdb::WorkspaceViewModel::gameTableBusy, [&] { return !tableBusy; });

    const auto source = std::make_shared<const std::vector<chesscore::GameSource>>(
        std::vector{chesscore::open_game_source(database.toStdWString()).value()});
    const auto finish = [&] { wait(direct, &RatingsViewModel::changed, [&] { return !direct.busy(); }); };
    auto* model = direct.model();
    const auto cell = [&](int row, int column) { return model->index(row, column).data(Qt::UserRole); };

    direct.calculate({source, nullptr, QStringLiteral("League")}, {2400, {}, 50});
    finish();
    INFO(direct.status().toStdString());
    REQUIRE(model->rowCount() == 3);
    CHECK(cell(0, RatingsViewModel::Player).toString() == QString::fromUtf8("Müller, Karl"));
    CHECK(cell(1, RatingsViewModel::Player).toString() == QStringLiteral("Smith \"Ace\""));
    CHECK(cell(2, RatingsViewModel::Player).toString() == QString::fromUtf8("Ionț"));
    double sum = 0;
    int games = 0;
    for (int row = 0; row < 3; ++row) {
        sum += cell(row, RatingsViewModel::Rating).toDouble();
        games += cell(row, RatingsViewModel::Games).toInt();
        CHECK(cell(row, RatingsViewModel::Error).toDouble() > 0);
    }
    CHECK(std::abs(sum / 3 - 2400) < 0.2);
    CHECK(games == 600);
    CHECK(direct.status().contains(QStringLiteral("3 players")));
    CHECK(direct.status().contains(QStringLiteral("Left out: 3 players")));
    CHECK(direct.status().contains(QStringLiteral("Skipped: 1 game")));

    SECTION("A fixed player gets the chosen rating")
    {
        direct.calculate({source, nullptr, {}}, {2000, QStringLiteral("Smith \"Ace\""), 0});
        finish();
        CHECK(cell(1, RatingsViewModel::Rating).toDouble() == 2000);
        CHECK_FALSE(cell(1, RatingsViewModel::Error).isValid());
        direct.calculate({source, nullptr, {}}, {2000, QStringLiteral("Nobody"), 0});
        finish();
        CHECK(direct.status().contains(QStringLiteral("Nobody")));
        CHECK(model->rowCount() == 3);
    }
    SECTION("Stopping the simulations keeps the ratings")
    {
        direct.calculate({source, nullptr, {}}, {2400, {}, 10000});
        wait(direct, &RatingsViewModel::changed, [&] { return direct.status().contains(QStringLiteral("simulations")); });
        direct.stop();
        CHECK_FALSE(direct.busy());
        CHECK(model->rowCount() == 3);
        direct.calculate({source, nullptr, {}}, {2400, {}, 0});
        finish();
        CHECK(model->rowCount() == 3);
    }
    SECTION("Sorting and export use the displayed rows")
    {
        model->sort(RatingsViewModel::Rating, Qt::AscendingOrder);
        CHECK(cell(0, RatingsViewModel::Rank).toInt() == 3);
        const auto file = area.filePath(QStringLiteral("ratings.csv"));
        direct.exportCsv(file);
        QFile csv(file);
        REQUIRE(csv.open(QIODevice::ReadOnly));
        const auto lines = csv.readAll().split('\n');
        CHECK(lines.size() == 5);
        CHECK(lines[2].contains("\"Smith \"\"Ace\"\"\""));
        CHECK(direct.status().contains(QStringLiteral("Saved 3 players to ratings.csv.")));
        CHECK(direct.status().contains(QStringLiteral("rated")));
    }
    SECTION("Groups of one player are refused")
    {
        direct.calculate({source, nullptr, {}}, {2400, {}, 0, 1000});
        finish();
        CHECK(direct.status().contains(QStringLiteral("at least 1000 games")));
        const auto decisive = std::make_shared<const std::vector<std::uint32_t>>(std::vector<std::uint32_t>{300});
        direct.calculate({source, decisive, {}}, {2400, {}, 0});
        finish();
        CHECK(direct.status().contains(QStringLiteral("no group of players")));
    }
    SECTION("The workspace passes its filter")
    {
        workspace.filterGameTable({}, QStringLiteral("Other"), {});
        wait(workspace, &ocdb::WorkspaceViewModel::gameTableBusy, [&] { return !tableBusy; });
        workspace.calculateRatings({2400, {}, 0});
        REQUIRE(ratings.busy());
        wait(ratings, &RatingsViewModel::changed, [&] { return !ratings.busy(); });
        CHECK(ratings.model()->rowCount() == 2);
        CHECK(ratings.status().contains(QStringLiteral("Other")));

        // The result belongs to its database.
        workspace.openGameDatabase(database);
        wait(workspace, &ocdb::WorkspaceViewModel::gameTableBusy, [&] { return !tableBusy; });
        CHECK(ratings.model()->rowCount() == 0);
        CHECK(ratings.status().isEmpty());
    }
}
