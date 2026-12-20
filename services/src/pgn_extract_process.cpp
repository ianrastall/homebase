#include <ocdb/pgn_extract_process.hpp>

#include <chesscore/database.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <filesystem>
#include <stdexcept>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ocdb::services {
namespace {

constexpr auto sameMovesName = "same-moves.pgn";
constexpr auto singleName = "games.pgn";
constexpr qint64 chunk = 1024 * 1024;

bool isAscii(const QString& text)
{
    return std::ranges::all_of(text, [](QChar c) { return c.unicode() < 128; });
}

QByteArray windows1252(const QString& text)
{
    const auto wide = text.toStdWString();
    BOOL replaced = FALSE;
    const auto length = static_cast<int>(wide.size());
    const int size = WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, wide.data(), length, nullptr, 0, nullptr, &replaced);
    if (size <= 0 || replaced) return {};
    QByteArray bytes(size, Qt::Uninitialized);
    WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, wide.data(), length, bytes.data(), size, nullptr, nullptr);
    return bytes;
}

QString siblingPath(const QString& output, const QString& suffix)
{
    const QFileInfo file(output);
    return file.absoluteDir().filePath(file.completeBaseName() + suffix);
}

QString sameMovesPath(const PgnExtractJob& job)
{
    return siblingPath(job.output, QStringLiteral("-same-moves.pgn"));
}

QString reportPath(const PgnExtractJob& job)
{
    return siblingPath(job.output, QStringLiteral("-report.txt"));
}

void copyFile(const QString& source, const QString& destination, std::stop_token stop)
{
    QFile in(source), out(destination);
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        throw std::runtime_error("Could not stage an input file for pgn-extract.");
    while (!in.atEnd()) {
        if (stop.stop_requested()) return;
        const auto bytes = in.read(chunk);
        if (bytes.isEmpty() || out.write(bytes) != bytes.size())
            throw std::runtime_error("Could not stage an input file for pgn-extract. Check the free disk space.");
    }
    if (!out.flush()) throw std::runtime_error("Could not stage an input file for pgn-extract. Check the free disk space.");
}

// pgn-extract writes the Event tag first in every game, at the start of a line.
quint64 countGames(const QString& path, std::stop_token stop)
{
    constexpr QByteArrayView marker("\n[Event \"");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Could not read the pgn-extract output.");
    quint64 count = 0;
    QByteArray bytes("\n");
    while (!stop.stop_requested()) {
        const auto next = file.read(chunk);
        if (next.isEmpty()) break;
        bytes += next;
        for (qsizetype at = 0; (at = bytes.indexOf(marker, at)) >= 0; at += marker.size()) ++count;
        bytes = bytes.right(marker.size() - 1);
    }
    if (file.error() != QFileDevice::NoError) throw std::runtime_error("Could not read the pgn-extract output.");
    if (count && !bytes.endsWith("\r\n\r\n") && !bytes.endsWith("\n\n"))
        throw std::runtime_error("The pgn-extract output is incomplete. Check the free disk space. No output was saved.");
    return count;
}

// Copies the problems in the input from the first bytes of the log. Returns false when there are none.
bool writeReport(QFile& log, qint64 bytes, const QString& namesPath, const QString& path, std::stop_token stop)
{
    QFile names(namesPath), report(path);
    while (log.pos() < bytes && !stop.stop_requested()) {
        const auto line = log.readLine();
        if (line.isEmpty()) break;
        if (line.startsWith("String length ") && line.contains(" is too long for the line length of ")) {
            // A note about line wrapping in the output, followed by the text and the game. Nothing is lost.
            log.readLine();
            log.readLine();
            continue;
        }
        if (!report.isOpen()) {
            if (line.trimmed().isEmpty()) continue;
            if (!names.open(QIODevice::ReadOnly) || !report.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                throw std::runtime_error("Could not write the report. No output was saved.");
            report.write(names.readAll());
        }
        if (report.write(line) != line.size()) throw std::runtime_error("Could not write the report. No output was saved.");
    }
    if (report.isOpen() && !report.flush()) throw std::runtime_error("Could not write the report. No output was saved.");
    return report.isOpen();
}

void moveFile(const QString& source, const QString& destination)
{
    // A virus scanner can hold a new file open for a moment.
    std::error_code error;
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (QFileInfo::exists(destination)) throw std::runtime_error("The output already exists. Choose a new name.");
        std::filesystem::rename(source.toStdWString(), destination.toStdWString(), error);
        if (!error) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    throw std::runtime_error("Could not save the output. Choose a new name in a writable folder.");
}

}

bool PgnExtractJob::filtered() const
{
    return !player.isEmpty() || !event.isEmpty() || !eco.isEmpty() || !result.isEmpty() || firstYear || lastYear ||
        minimumRating || minimumMoves || maximumMoves;
}

PgnExtractProcess::PgnExtractProcess(QObject* parent) : QObject(parent)
{
    process_.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) { args->flags |= CREATE_NO_WINDOW; });
    process_.setStandardOutputFile(QProcess::nullDevice());
    connect(&process_, &QProcess::readyReadStandardError, this, &PgnExtractProcess::readErrors);
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) complete(tr("Could not start pgn-extract: %1").arg(process_.errorString()));
    });
    connect(&process_, &QProcess::finished, this, &PgnExtractProcess::processFinished);
}

PgnExtractProcess::~PgnExtractProcess()
{
    worker_.request_stop();
    if (worker_.joinable()) worker_.join();
    process_.disconnect(this);
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(2000);
    }
}

QString PgnExtractProcess::problem(const PgnExtractJob& job)
{
    if (!QFileInfo(job.executable).isFile()) return tr("Choose pgn-extract.exe.");
    if (job.sources.isEmpty()) return tr("Add a PGN file or a database.");
    for (const auto& source : job.sources) {
        const QFileInfo file(source);
        const bool database = file.isDir() && QFileInfo(QDir(source).filePath(QStringLiteral("header.bin"))).isFile();
        if (!file.isFile() && !database) return tr("%1 is not a PGN file or a Homebase database.").arg(source);
    }
    if (job.output.isEmpty() || !QFileInfo(job.output).absoluteDir().exists()) return tr("Choose an output in an existing folder.");
    QStringList outputs{job.output};
    if (job.split == PgnExtractJob::Split::None) {
        outputs.append(reportPath(job));
        if (job.separateSameMoves) outputs.append(sameMovesPath(job));
    }
    for (const auto& output : outputs)
        if (QFileInfo::exists(output)) return tr("%1 already exists. Choose a new output name.").arg(QDir::toNativeSeparators(output));
    for (const auto& text : {job.player, job.event}) {
        if (text.contains(u'"') || text.contains(u'\n') || text.contains(u'\r'))
            return tr("Player and event filters cannot contain double quotes.");
    }
    static const QRegularExpression eco(QStringLiteral("\\A[A-E][0-9]{0,2}\\z"));
    if (!job.eco.isEmpty() && !eco.match(job.eco).hasMatch()) return tr("Enter an ECO code or its start, such as B or B90.");
    if (job.firstYear && job.lastYear && job.firstYear > job.lastYear) return tr("The first year is after the last year.");
    if (job.minimumMoves && job.maximumMoves && job.minimumMoves > job.maximumMoves)
        return tr("The minimum number of moves is above the maximum.");
    if (job.classify && !QFileInfo(QFileInfo(job.executable).absoluteDir().filePath(QStringLiteral("eco.pgn"))).isFile())
        return tr("Adding ECO codes needs eco.pgn in the same folder as pgn-extract.exe.");
    return {};
}

QByteArray PgnExtractProcess::criteria(const PgnExtractJob& job)
{
    // Entries for the same tag are alternatives. The text goes out in both encodings that PGN files commonly use.
    QByteArray text;
    const auto add = [&](QByteArrayView tag, const QString& value) {
        if (value.isEmpty()) return;
        const auto utf8 = value.toUtf8();
        text += tag.toByteArray() + " \"" + utf8 + "\"\n";
        const auto ansi = windows1252(value);
        if (!ansi.isEmpty() && ansi != utf8) text += tag.toByteArray() + " \"" + ansi + "\"\n";
    };
    add("Player", job.player);
    add("Event", job.event);
    add("Result", job.result);
    add("ECO", job.eco);
    const auto year = [](int value) { return QByteArray::number(value).rightJustified(4, '0'); };
    if (job.firstYear) text += "Date >= \"" + year(job.firstYear) + "\"\n";
    // A bare year sorts before the dates inside it, so the last year ends where the next one starts.
    if (job.lastYear) text += "Date < \"" + year(job.lastYear + 1) + "\"\n";
    if (job.minimumRating) {
        const auto rating = QByteArray::number(job.minimumRating);
        text += "WhiteElo >= \"" + rating + "\"\nBlackElo >= \"" + rating + "\"\n";
    }
    return text;
}

QStringList PgnExtractProcess::arguments(const PgnExtractJob& job)
{
    using Split = PgnExtractJob::Split;
    // --summary has to follow -s. Paths are relative to the folder that receives the output.
    QStringList args{QStringLiteral("-l../log.txt"), QStringLiteral("-s"), QStringLiteral("--summary"), QStringLiteral("-f../sources.txt")};
    if (!criteria(job).isEmpty()) args << QStringLiteral("--tagsubstr") << QStringLiteral("-t../criteria.txt");
    // --minmoves and --maxmoves ignore the maximum when both are equal. The ply limits do not.
    if (job.minimumMoves) args << QStringLiteral("--minply") << QString::number(job.minimumMoves * 2 - 1);
    if (job.maximumMoves) args << QStringLiteral("--maxply") << QString::number(job.maximumMoves * 2);
    if (job.classify)
        args << QStringLiteral("-e") + QDir::toNativeSeparators(QFileInfo(job.executable).absoluteDir().filePath(QStringLiteral("eco.pgn")));
    if (job.separateSameMoves) args << QStringLiteral("-d") + QLatin1StringView(sameMovesName);
    if (job.fixResults) args << QStringLiteral("--fixresulttags");
    if (job.removeComments) args << QStringLiteral("-C");
    if (job.removeVariations) args << QStringLiteral("-V");
    if (job.removeGlyphs) args << QStringLiteral("-N");
    if (job.sevenTagsOnly) args << QStringLiteral("-7");
    switch (job.split) {
    case Split::None: args << QStringLiteral("-o") + QLatin1StringView(singleName); break;
    case Split::GameCount: args << QStringLiteral("-#%1").arg(job.gamesPerFile); break;
    case Split::EcoLetter: args << QStringLiteral("-E1"); break;
    case Split::EcoGroup: args << QStringLiteral("-E2"); break;
    case Split::EcoCode: args << QStringLiteral("-E3"); break;
    }
    return args;
}

void PgnExtractProcess::start(const PgnExtractJob& job)
{
    if (running()) return;
    result_ = {};
    if (const auto error = problem(job); !error.isEmpty()) {
        emit finished(error, result_);
        return;
    }
    job_ = job;
    job_.executable = QFileInfo(job.executable).absoluteFilePath();
    job_.output = QFileInfo(job.output).absoluteFilePath();
    cancelled_ = false;
    errors_.clear();
    pendingErrors_.clear();
    staging_ = std::make_unique<QTemporaryDir>(
        QFileInfo(job_.output).absoluteDir().filePath(QStringLiteral(".homebase-pgn-XXXXXX")));
    if (!staging_->isValid() || !QDir(staging_->path()).mkdir(QStringLiteral("output"))) {
        complete(tr("Could not create a staging folder beside the output."));
        return;
    }
    emit progress(tr("Preparing the input…"), 0);
    runWorker([job = job_, folder = staging_->path()](std::stop_token stop) -> QString {
        const QDir staging(folder);
        QByteArray list, names;
        int index = 0;
        for (const auto& source : job.sources) {
            if (stop.stop_requested()) return {};
            auto path = QFileInfo(source).absoluteFilePath();
            const bool database = QFileInfo(path).isDir();
            // pgn-extract opens files by their ANSI names, so other names go through a link or a copy.
            if (database || !isAscii(path)) {
                const auto name = QStringLiteral("input-%1.pgn").arg(++index);
                const auto target = staging.filePath(name);
                if (database) {
                    const std::array databases{std::filesystem::path(path.toStdWString())};
                    const auto exported = chesscore::export_databases(databases, target.toStdWString(), stop);
                    if (!exported && !stop.stop_requested()) return QString::fromUtf8(exported.error());
                } else {
                    std::error_code error;
                    std::filesystem::create_hard_link(path.toStdWString(), target.toStdWString(), error);
                    if (error) copyFile(path, target, stop);
                }
                names += name.toUtf8() + " is " + QDir::toNativeSeparators(path).toUtf8() + "\r\n";
                list += "../" + name.toLatin1() + "\n";
            } else {
                list += QDir::toNativeSeparators(path).toLatin1() + "\n";
            }
        }
        const auto write = [&](const QString& name, const QByteArray& bytes) {
            QFile file(staging.filePath(name));
            if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(bytes) != bytes.size() || !file.flush())
                throw std::runtime_error("Could not write to the staging folder.");
        };
        write(QStringLiteral("sources.txt"), list);
        write(QStringLiteral("names.txt"), names);
        write(QStringLiteral("criteria.txt"), criteria(job));
        return {};
    }, [this] { launch(); });
}

void PgnExtractProcess::runWorker(std::function<QString(std::stop_token)> work, std::function<void()> next)
{
    try {
        worker_ = std::jthread([this, work = std::move(work), next = std::move(next)](std::stop_token stop) {
            QString error;
            try {
                error = work(stop);
            } catch (const std::exception& problem) {
                error = QString::fromUtf8(problem.what());
            }
            QMetaObject::invokeMethod(this, [this, error, next] {
                if (error.isEmpty()) next();
                else complete(error);
            }, Qt::QueuedConnection);
        });
    } catch (const std::exception& error) {
        complete(QString::fromUtf8(error.what()));
    }
}

void PgnExtractProcess::launch()
{
    if (cancelled_) {
        complete({});
        return;
    }
    emit progress(tr("Reading games…"), 0);
    process_.setWorkingDirectory(QDir(staging_->path()).filePath(QStringLiteral("output")));
    process_.start(job_.executable, arguments(job_));
}

void PgnExtractProcess::readErrors()
{
    // The running count ends in a carriage return. Diagnostics end in a line feed.
    pendingErrors_ += process_.readAllStandardError();
    quint64 games = 0;
    qsizetype start = 0;
    for (qsizetype at = 0; at < pendingErrors_.size(); ++at) {
        if (pendingErrors_[at] != '\r' && pendingErrors_[at] != '\n') continue;
        const auto line = pendingErrors_.sliced(start, at - start).trimmed();
        start = at + 1;
        if (line.startsWith("Games:")) games = line.mid(6).trimmed().toULongLong();
        else if (!line.isEmpty() && errors_.size() < 4000) errors_ += QString::fromLocal8Bit(line) + u'\n';
    }
    pendingErrors_.remove(0, start);
    if (games && !cancelled_) emit progress(tr("Reading games…"), games);
}

void PgnExtractProcess::processFinished(int code, QProcess::ExitStatus status)
{
    readErrors();
    if (!pendingErrors_.trimmed().isEmpty()) errors_ += QString::fromLocal8Bit(pendingErrors_.trimmed());
    if (cancelled_) {
        complete({});
        return;
    }
    if (status != QProcess::NormalExit || code != 0) {
        if (errors_.contains(QStringLiteral("--summary"))) {
            complete(tr("This copy of pgn-extract is too old. Use version 26-05 or later."));
            return;
        }
        QFile log(QDir(staging_->path()).filePath(QStringLiteral("log.txt")));
        if (errors_.trimmed().isEmpty() && log.open(QIODevice::ReadOnly)) {
            if (log.size() > 2000) log.seek(log.size() - 2000);
            errors_ = QString::fromUtf8(log.readAll());
        }
        const auto detail = errors_.trimmed();
        complete(status != QProcess::NormalExit ? tr("pgn-extract stopped unexpectedly. No output was saved.\n%1").arg(detail).trimmed()
            : tr("pgn-extract exited with code %1. No output was saved.\n%2").arg(code).arg(detail).trimmed());
        return;
    }
    publish();
}

void PgnExtractProcess::publish()
{
    emit progress(tr("Checking the output…"), 0);
    const auto result = std::make_shared<PgnExtractResult>();
    runWorker([job = job_, folder = staging_->path(), result](std::stop_token stop) -> QString {
        const QDir staging(folder);
        const QDir output(staging.filePath(QStringLiteral("output")));
        QFile log(staging.filePath(QStringLiteral("log.txt")));
        if (!log.open(QIODevice::ReadOnly)) return tr("pgn-extract left no log. No output was saved.");
        log.seek(std::max<qint64>(0, log.size() - 400));
        const auto tail = log.readAll();
        static const QRegularExpression summary(QStringLiteral("(?:^|\\n)(\\d+) games? matched out of (\\d+)\\.\\s*\\z"));
        const auto match = summary.match(QString::fromLatin1(tail));
        if (!match.hasMatch()) return tr("pgn-extract did not report its totals. No output was saved.");
        const auto matched = match.captured(1).toULongLong();
        result->read = match.captured(2).toULongLong();

        const auto sameMoves = QLatin1StringView(sameMovesName);
        quint64 found = 0;
        for (const auto& name : output.entryList({QStringLiteral("*.pgn")}, QDir::Files)) {
            const auto games = countGames(output.filePath(name), stop);
            if (stop.stop_requested()) return {};
            found += games;
            if (name == sameMoves) {
                result->sameMoves = games;
                if (games == 0) QFile::remove(output.filePath(name));
            } else {
                ++result->files;
            }
        }
        // pgn-extract reports success even when it could not write everything. A comment can look like an extra game.
        if (found < matched || result->sameMoves > matched || matched > result->read)
            return tr("The pgn-extract output is incomplete. Check the free disk space. No output was saved.");
        result->written = matched - result->sameMoves;
        if (result->written == 0 && result->sameMoves == 0) return job.filtered()
            ? tr("No games matched. No output was saved.") : tr("pgn-extract found no readable games. No output was saved.");

        const auto report = staging.filePath(QStringLiteral("report.txt"));
        log.seek(0);
        const bool reported = writeReport(log, log.size() - match.capturedLength(), staging.filePath(QStringLiteral("names.txt")), report, stop);
        log.close();
        if (stop.stop_requested()) return {};

        const bool split = job.split != PgnExtractJob::Split::None;
        const auto finalReport = split ? QDir(job.output).filePath(QStringLiteral("report.txt")) : reportPath(job);
        const auto finalSameMoves = split ? QDir(job.output).filePath(sameMoves) : sameMovesPath(job);
        if (split) {
            if (reported) moveFile(report, output.filePath(QStringLiteral("report.txt")));
            moveFile(output.path(), job.output);
        } else {
            // The main file goes last, so it appears only when the files that explain it are in place.
            QStringList published;
            try {
                const auto publishFile = [&](const QString& from, const QString& to) {
                    moveFile(from, to);
                    published.append(to);
                };
                if (reported) publishFile(report, finalReport);
                if (result->sameMoves) publishFile(output.filePath(sameMoves), finalSameMoves);
                publishFile(output.filePath(QLatin1StringView(singleName)), job.output);
            } catch (...) {
                for (const auto& file : published) QFile::remove(file);
                throw;
            }
        }
        result->output = job.output;
        if (reported) result->reportFile = finalReport;
        if (result->sameMoves) result->sameMovesFile = finalSameMoves;
        return {};
    }, [this, result] {
        // A cancellation that arrives after the files are in place has nothing left to stop.
        if (!result->output.isEmpty()) cancelled_ = false;
        result_ = *result;
        complete({});
    });
}

void PgnExtractProcess::cancel()
{
    if (!running() || cancelled_) return;
    cancelled_ = true;
    worker_.request_stop();
    emit progress(tr("Cancelling…"), 0);
    if (process_.state() != QProcess::NotRunning) process_.kill();
}

void PgnExtractProcess::complete(const QString& error)
{
    const auto message = cancelled_ ? tr("Cancelled. No output was saved.") : error;
    const auto result = message.isEmpty() ? result_ : PgnExtractResult{};
    staging_.reset();
    emit finished(message, result);
}

}
