#include <ocdb/pgn_extract_view_model.hpp>

#include <chesscore/database.hpp>

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <sstream>

using ocdb::services::PgnExtractJob;
using ocdb::services::PgnExtractProcess;

namespace {

QByteArray game(const char* event, const char* white, const char* black, const char* date, int whiteElo, int blackElo,
    const char* moves, const char* result = "1-0")
{
    auto text = QByteArray("[Event \"") + event + "\"]\n[White \"" + white + "\"]\n[Black \"" + black + "\"]\n[Date \"" + date + "\"]\n";
    if (whiteElo) text += "[WhiteElo \"" + QByteArray::number(whiteElo) + "\"]\n";
    if (blackElo) text += "[BlackElo \"" + QByteArray::number(blackElo) + "\"]\n";
    return text + "[Result \"" + result + "\"]\n\n" + moves + ' ' + result + "\n\n";
}

void save(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write(bytes) == bytes.size());
}

QByteArray load(const QString& path)
{
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

QStringList events(const QString& path)
{
    QStringList names;
    for (const auto& line : load(path).split('\n'))
        if (line.startsWith("[Event \"")) names += QString::fromLatin1(line.sliced(8, line.lastIndexOf('"') - 8));
    return names;
}

void run(ocdb::PgnExtractViewModel& model, const PgnExtractJob& job, bool cancel = false)
{
    QEventLoop loop;
    QObject::connect(&model, &ocdb::PgnExtractViewModel::changed, &loop, [&] { if (!model.running()) loop.quit(); });
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(60000);
    model.run(job);
    if (cancel) model.cancel();
    if (model.running()) loop.exec();
    INFO(model.status().toStdString());
    REQUIRE_FALSE(model.running());
}

}

TEST_CASE("pgn-extract jobs turn filters into criteria that match whole years and both text encodings")
{
    PgnExtractJob job;
    CHECK_FALSE(job.filtered());
    CHECK(PgnExtractProcess::criteria(job).isEmpty());
    CHECK_FALSE(PgnExtractProcess::arguments(job).contains(QStringLiteral("-t../criteria.txt")));

    job.player = QString::fromUtf8("Müller");
    job.firstYear = 2000;
    job.lastYear = 2005;
    job.minimumRating = 2400;
    job.minimumMoves = 2;
    job.maximumMoves = 2;
    CHECK(job.filtered());
    CHECK(PgnExtractProcess::criteria(job) == "Player \"M\xc3\xbcller\"\nPlayer \"M\xfcller\"\nDate >= \"2000\"\nDate < \"2006\"\n"
        "WhiteElo >= \"2400\"\nBlackElo >= \"2400\"\n");
    const auto arguments = PgnExtractProcess::arguments(job).join(u' ');
    CHECK(arguments.contains(QStringLiteral("--tagsubstr -t../criteria.txt")));
    CHECK(arguments.contains(QStringLiteral("--minply 3 --maxply 4")));

    // Text outside Windows-1252 goes out as UTF-8 only.
    job = {};
    job.player = QString::fromUtf8("Карпов");
    CHECK(PgnExtractProcess::criteria(job).count("Player") == 1);
}

TEST_CASE("pgn-extract jobs with unusable settings are refused before anything runs")
{
    QTemporaryDir area;
    REQUIRE(area.isValid());
    save(area.filePath(QStringLiteral("tool.exe")), "tool");
    save(area.filePath(QStringLiteral("in.pgn")), "*\n");
    PgnExtractJob valid;
    valid.executable = area.filePath(QStringLiteral("tool.exe"));
    valid.sources = {area.filePath(QStringLiteral("in.pgn"))};
    valid.output = area.filePath(QStringLiteral("out.pgn"));
    REQUIRE(PgnExtractProcess::problem(valid).isEmpty());

    const auto refused = [&](auto change) {
        auto job = valid;
        change(job);
        return !PgnExtractProcess::problem(job).isEmpty();
    };
    CHECK(refused([](auto& job) { job.executable.clear(); }));
    CHECK(refused([](auto& job) { job.sources.clear(); }));
    CHECK(refused([&](auto& job) { job.sources = {area.path()}; }));
    CHECK(refused([&](auto& job) { job.output = job.sources.front(); }));
    CHECK(refused([](auto& job) { job.output += QStringLiteral("/missing/out.pgn"); }));
    CHECK(refused([](auto& job) { job.player = QStringLiteral("a\" b"); }));
    CHECK(refused([](auto& job) { job.eco = QStringLiteral("F1"); }));
    CHECK(refused([](auto& job) { job.firstYear = 2001; job.lastYear = 2000; }));
    CHECK(refused([](auto& job) { job.minimumMoves = 9; job.maximumMoves = 8; }));
    CHECK(refused([](auto& job) { job.classify = true; }));
    save(area.filePath(QStringLiteral("out-report.txt")), "kept");
    CHECK(refused([](auto&) {}));
}

TEST_CASE("pgn-extract filters, cleans and splits PGN files and databases without losing games silently")
{
    const auto executable = qEnvironmentVariable("OCDB_TEST_PGN_EXTRACT");
    if (executable.isEmpty()) SKIP("Set OCDB_TEST_PGN_EXTRACT for this integration check.");
    QTemporaryDir area;
    REQUIRE(area.isValid());
    const auto path = [&](const QString& name) { return area.filePath(name); };
    // The name is outside the ANSI code page, which pgn-extract cannot open directly.
    const auto input = path(QString::fromUtf8("Партии 棋.pgn"));
    save(input, game("one", "M\xc3\xbcller, Karl", "Bo", "2000.01.01", 2650, 2300, "1.e4 {note} e5 $1 2.Nf3 (2.f4)")
        + game("two", "Smith", "Cy", "2005.12.31", 2650, 2500, "1.e4 e5 2.Nf3")
        + game("three", "Di", "M\xfcller, Karl", "2005", 2400, 2500, "1.d4 d5")
        + game("illegal", "Ed", "Fa", "2006.??.??", 2400, 2500, "1.e4 e5 2.Qa5")
        + game("four", "Gi", "Ha", "????.??.??", 0, 0, "1.c4"));

    ocdb::PgnExtractViewModel model(nullptr, executable);
    model.addSources({input, input});
    REQUIRE(model.sources().size() == 1);

    PgnExtractJob job;
    job.output = path(QStringLiteral("clean.pgn"));
    job.separateSameMoves = true;
    job.removeComments = job.removeVariations = job.removeGlyphs = true;
    run(model, job);
    INFO(model.status().toStdString());
    CHECK(events(job.output) == QStringList{"one", "three", "four"});
    CHECK(model.result().read == 5);
    CHECK(model.result().written == 3);
    CHECK(model.result().sameMoves == 1);
    CHECK(model.result().excluded() == 1);
    CHECK(events(model.result().sameMovesFile) == QStringList{"two"});
    const auto report = load(model.result().reportFile);
    CHECK(report.contains("Qa5"));
    CHECK(report.contains(QString::fromUtf8("Партии 棋.pgn").toUtf8()));
    const auto cleaned = load(job.output);
    CHECK_FALSE(cleaned.contains("note"));
    CHECK_FALSE(cleaned.contains("$1"));
    CHECK_FALSE(cleaned.contains("f4"));

    SECTION("An existing output is never replaced")
    {
        run(model, job);
        CHECK(model.result().output.isEmpty());
        CHECK(load(job.output) == cleaned);
    }
    SECTION("Filters find both encodings, whole years and equal move limits")
    {
        PgnExtractJob names;
        names.output = path(QStringLiteral("names.pgn"));
        names.player = QString::fromUtf8("Müller");
        run(model, names);
        CHECK(events(names.output) == QStringList{"one", "three"});
        PgnExtractJob years;
        years.output = path(QStringLiteral("years.pgn"));
        years.firstYear = 2005;
        years.lastYear = 2005;
        years.minimumRating = 2400;
        run(model, years);
        CHECK(events(years.output) == QStringList{"two", "three"});
        PgnExtractJob moves;
        moves.output = path(QStringLiteral("moves.pgn"));
        moves.minimumMoves = moves.maximumMoves = 1;
        run(model, moves);
        CHECK(events(moves.output) == QStringList{"three", "four"});
        PgnExtractJob nobody;
        nobody.output = path(QStringLiteral("nobody.pgn"));
        nobody.player = QStringLiteral("Nobody");
        run(model, nobody);
        CHECK(model.result().output.isEmpty());
        CHECK_FALSE(QFile::exists(nobody.output));
    }
    SECTION("Splitting writes a folder")
    {
        PgnExtractJob split;
        split.output = path(QStringLiteral("split"));
        split.split = PgnExtractJob::Split::GameCount;
        split.gamesPerFile = 3;
        run(model, split);
        CHECK(events(split.output + QStringLiteral("/1.pgn")).size() == 3);
        CHECK(events(split.output + QStringLiteral("/2.pgn")).size() == 1);
        CHECK(model.result().files == 2);
        CHECK(model.result().written == 4);
        CHECK(QFile::exists(split.output + QStringLiteral("/report.txt")));
    }
    SECTION("A long source path is not reported as a problem in the games")
    {
        const auto folder = QString(60, u'a');
        REQUIRE(QDir(area.path()).mkdir(folder));
        const auto repeated = path(folder + QStringLiteral("/games.pgn"));
        save(repeated, game("first", "A", "B", "2020.01.01", 0, 0, "1.b4") + game("second", "C", "D", "2021.01.01", 0, 0, "1.b4"));
        model.removeSource(0);
        model.addSources({repeated});
        PgnExtractJob quiet;
        quiet.output = path(QStringLiteral("quiet.pgn"));
        quiet.separateSameMoves = true;
        run(model, quiet);
        CHECK(events(quiet.output) == QStringList{"first"});
        CHECK(model.result().sameMoves == 1);
        CHECK(model.result().reportFile.isEmpty());
    }
    SECTION("A database is exported as input")
    {
        const auto database = path(QString::fromUtf8("базa.ocdb"));
        std::istringstream pgn((game("stored", "A", "B", "2020.01.01", 0, 0, "1.b4") + game("other", "A", "B", "2021.01.01", 0, 0, "1.b3")).toStdString());
        REQUIRE(chesscore::import_pgn(pgn, database.toStdWString(), chesscore::PgnEncoding::utf8));
        model.removeSource(0);
        model.addSources({database});
        PgnExtractJob stored;
        stored.output = path(QStringLiteral("stored.pgn"));
        stored.event = QStringLiteral("tor");
        run(model, stored);
        CHECK(events(stored.output) == QStringList{"stored"});
        CHECK(model.result().reportFile.isEmpty());
    }
    SECTION("Cancelling leaves nothing behind")
    {
        PgnExtractJob cancelled;
        cancelled.output = path(QStringLiteral("cancelled.pgn"));
        run(model, cancelled, true);
        CHECK(model.result().output.isEmpty());
        CHECK_FALSE(QFile::exists(cancelled.output));
    }
    // Staging folders are gone and the input is untouched.
    CHECK(QDir(area.path()).entryList({QStringLiteral(".homebase-*")}, QDir::Dirs | QDir::Hidden).isEmpty());
    CHECK(events(input).size() == 5);
}
