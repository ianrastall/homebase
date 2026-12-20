#include <ocdb/fastchess_process.hpp>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QProcess>
#include <QSet>
#include <QUuid>

#include <stdexcept>
#include <cstddef>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <signal.h>
#endif

namespace ocdb::services {
namespace {

QString engineId(int index) { return QStringLiteral("Engine-%1").arg(index + 1); }

QString seconds(int milliseconds)
{
    return QString::number(static_cast<double>(milliseconds) / 1000, 'f', 3);
}

#ifdef _WIN32
class EngineJob {
public:
    EngineJob() : handle_(CreateJobObjectW(nullptr, nullptr))
    {
        if (!handle_) throw std::runtime_error("Could not create the tournament process group.");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(handle_, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            CloseHandle(handle_);
            throw std::runtime_error("Could not contain the tournament processes.");
        }
    }

    ~EngineJob()
    {
        if (attributes_) DeleteProcThreadAttributeList(attributes_);
        if (handle_) CloseHandle(handle_);
    }

    void configure(QProcess& process)
    {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        storage_.resize(static_cast<std::size_t>(size));
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
            throw std::runtime_error("Could not initialize the tournament process group.");
        }
        attributes_ = attributes;
        if (!UpdateProcThreadAttribute(attributes_, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &handle_, sizeof(handle_), nullptr, nullptr)) {
            throw std::runtime_error("Could not attach the tournament process group.");
        }
        process.setCreateProcessArgumentsModifier([this](QProcess::CreateProcessArguments* args) {
            startup_.StartupInfo = *args->startupInfo;
            startup_.StartupInfo.cb = sizeof(startup_);
            startup_.lpAttributeList = attributes_;
            args->startupInfo = &startup_.StartupInfo;
            args->flags |= CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT;
        });
    }

    void stop() { TerminateJobObject(handle_, 1); }

private:
    HANDLE handle_;
    std::vector<std::byte> storage_;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes_ = nullptr;
    STARTUPINFOEXW startup_{};
};

QString enginePath(QString path)
{
    if (QString::fromLocal8Bit(path.toLocal8Bit()) == path) return path;
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    const DWORD required = GetShortPathNameW(native.c_str(), nullptr, 0);
    if (required > 0) {
        std::wstring shortPath(required, L'\0');
        const DWORD length = GetShortPathNameW(native.c_str(), shortPath.data(), required);
        if (length > 0 && length < required) {
            shortPath.resize(length);
            path = QString::fromStdWString(shortPath);
            if (QString::fromLocal8Bit(path.toLocal8Bit()) == path) return path;
        }
    }
    throw std::runtime_error("Fastchess cannot open an engine in this Windows path. Choose a path supported by the Windows system code page.");
}
#else
QString enginePath(QString path) { return path; }
#endif

QStringList arguments(const TournamentSetup& setup)
{
    QStringList args;
    for (int index = 0; index < setup.engines.size(); ++index) {
        const QFileInfo engine(setup.engines[index].executable);
        if (!engine.isFile()) throw std::runtime_error("Could not find the executable for " + setup.engines[index].name.toStdString());
        args << QStringLiteral("-engine") << QStringLiteral("cmd=") + enginePath(engine.absoluteFilePath())
             << QStringLiteral("dir=") + enginePath(engine.absolutePath()) << QStringLiteral("name=") + engineId(index);
    }
    args << QStringLiteral("-each") << QStringLiteral("proto=uci")
         << QStringLiteral("tc=%1+%2").arg(seconds(setup.baseMilliseconds), seconds(setup.incrementMilliseconds))
         << QStringLiteral("-rounds") << QString::number(setup.rounds) << QStringLiteral("-repeat")
         << QStringLiteral("-concurrency") << QString::number(setup.concurrency)
         << QStringLiteral("-events") << QStringLiteral("file=events.ndjson")
         << QStringLiteral("-pgnout") << QStringLiteral("file=fastchess.pgn") << QStringLiteral("append=false") << QStringLiteral("min=true")
         << QStringLiteral("-autosaveinterval") << QStringLiteral("0");
    return args;
}

class TailFile {
public:
    explicit TailFile(const QString& path) : file_(path) {}

    void read(const auto& line)
    {
        if (!file_.isOpen() && !file_.open(QIODevice::ReadOnly)) return;
        while (true) {
            const auto block = file_.read(65536);
            if (block.isEmpty()) return;
            pending_ += block;
            qsizetype start = 0;
            for (auto end = pending_.indexOf('\n', start); end >= 0; end = pending_.indexOf('\n', start)) {
                auto value = pending_.mid(start, end - start);
                if (value.endsWith('\r')) value.chop(1);
                line(value);
                start = end + 1;
            }
            pending_.remove(0, start);
            if (pending_.size() > 1024 * 1024) throw std::runtime_error("Fastchess wrote an oversized line.");
        }
    }

private:
    QFile file_;
    QByteArray pending_;
};

class FinishedPgn {
public:
    struct Game {
        int id;
        QString white;
        QString black;
        QString result;
    };

    FinishedPgn(const QDir& directory, const TournamentSetup& setup)
        : input_(directory.filePath(QStringLiteral("fastchess.pgn"))), output_(directory.filePath(QStringLiteral("completed.pgn"))),
          clock_(seconds(setup.baseMilliseconds) + u'+' + seconds(setup.incrementMilliseconds))
    {
        for (int index = 0; index < setup.engines.size(); ++index) names_.insert(engineId(index).toUtf8(), setup.engines[index].name.toUtf8());
    }

    void read(const auto& completed)
    {
        QByteArray batch;
        QList<Game> games;
        input_.read([&](const QByteArray& line) {
            if (line.isEmpty()) {
                if (game_.isEmpty()) return;
                if (headers_) {
                    game_ += "[TimeControl \"" + clock_.toUtf8() + "\"]\n\n";
                    headers_ = false;
                } else {
                    if (id_ > 0 && (result_ == "1-0" || result_ == "0-1" || result_ == "1/2-1/2") &&
                        lastMove_.endsWith(result_) && !imported_.contains(id_)) {
                        batch += game_ + '\n';
                        imported_.insert(id_);
                        games.append({id_, white_, black_, QString::fromLatin1(result_)});
                    }
                    game_.clear();
                    result_.clear();
                    lastMove_.clear();
                    white_.clear();
                    black_.clear();
                    headers_ = true;
                    id_ = 0;
                }
                return;
            }
            if (headers_) {
                if (line.startsWith("[GameId \"")) id_ = line.mid(9, line.size() - 11).toInt();
                if (line.startsWith("[Result \"")) result_ = line.mid(9, line.size() - 11);
                if (line.startsWith("[White \"") || line.startsWith("[Black \"")) {
                    const auto engine = line.mid(8, line.size() - 10);
                    (line.startsWith("[White") ? white_ : black_) = QString::fromLatin1(engine);
                    const auto alias = names_.value(engine);
                    if (!alias.isEmpty()) {
                        auto escaped = alias;
                        escaped.replace("\\", "\\\\");
                        escaped.replace("\"", "\\\"");
                        game_ += line.left(8) + escaped + "\"]\n";
                        return;
                    }
                }
            } else lastMove_ = line.trimmed();
            game_ += line + '\n';
            if (game_.size() > 64 * 1024 * 1024) throw std::runtime_error("Fastchess wrote an oversized PGN game.");
        });
        if (games.isEmpty()) return;
        if ((!output_.isOpen() && !output_.open(QIODevice::WriteOnly | QIODevice::Append)) ||
            output_.write(batch) != batch.size() || !output_.flush()) {
            throw std::runtime_error("Could not save completed games. The fastchess PGN is in the tournament folder.");
        }
        completed(std::move(batch), std::move(games));
    }

    int count() const { return static_cast<int>(imported_.size()); }

private:
    TailFile input_;
    QFile output_;
    QString clock_;
    QHash<QByteArray, QByteArray> names_;
    QSet<int> imported_;
    QByteArray game_, result_, lastMove_;
    QString white_, black_;
    int id_ = 0;
    bool headers_ = true;
};

QDir makeDirectory(const QString& root)
{
    const auto name = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-")) +
        QUuid::createUuid().toString(QUuid::Id128).left(8);
    QDir directory(root);
    if (!directory.mkpath(name) || !directory.cd(name)) throw std::runtime_error("Could not create the tournament folder.");
    return directory;
}

}

FastchessProcess::FastchessProcess(QObject* parent) : QObject(parent) {}
FastchessProcess::~FastchessProcess() { stop(); }

void FastchessProcess::start(const QString& executable, const QString& outputRoot, const TournamentSetup& setup)
{
    if (running_) return;
    running_ = true;
    const auto complete = [this](bool cancelled, QString error) {
        QMetaObject::invokeMethod(this, [this, cancelled, error = std::move(error)] {
            running_ = false;
            emit finished(cancelled, error);
        }, Qt::QueuedConnection);
    };
    try {
        worker_ = std::jthread([this, executable, outputRoot, setup, complete](std::stop_token stop) {
            try {
                if (!QFileInfo(executable).isFile()) throw std::runtime_error("Bundled fastchess was not found.");
                const auto args = arguments(setup);
                if (stop.stop_requested()) { complete(true, {}); return; }
                const auto directory = makeDirectory(outputRoot);
                const auto path = directory.absolutePath();
                QMetaObject::invokeMethod(this, [this, path] { emit directoryReady(path); }, Qt::QueuedConnection);
                TailFile eventFile(directory.filePath(QStringLiteral("events.ndjson")));
                FinishedPgn pgn(directory, setup);
                QFile log(directory.filePath(QStringLiteral("fastchess.log")));
                if (!log.open(QIODevice::WriteOnly | QIODevice::NewOnly)) throw std::runtime_error("Could not create the tournament log.");
                QString error;
                QString reason;
                int expected = 0;
                QSet<int> reportedResults;
                QHash<int, FinishedPgn::Game> pendingResults;
                {
#ifdef _WIN32
                    EngineJob job;
#endif
                    QProcess process;
#ifdef _WIN32
                    job.configure(process);
#else
                    process.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession);
#endif
                    process.setWorkingDirectory(path);
                    process.setProcessChannelMode(QProcess::MergedChannels);
                    process.start(QFileInfo(executable).absoluteFilePath(), args);
                    if (!process.waitForStarted(5000)) throw std::runtime_error(process.errorString().toStdString());
                    const auto update = [&] {
                        const auto output = process.readAllStandardOutput();
                        if (!output.isEmpty()) {
                            log.write(output);
                            log.flush();
                            const auto text = QString::fromUtf8(output.right(8192));
                            QMetaObject::invokeMethod(this, [this, text] { emit outputReady(text); }, Qt::QueuedConnection);
                        }
                        QList<QJsonObject> events;
                        eventFile.read([&](const QByteArray& line) {
                            const auto event = QJsonDocument::fromJson(line).object();
                            const auto type = event.value(QStringLiteral("event")).toString();
                            if (type == QStringLiteral("move") || type == QStringLiteral("thinking") || type.isEmpty()) return;
                            if (type == QStringLiteral("tournament_started")) {
                                if (event.value(QStringLiteral("schema")).toInt() != 1) throw std::runtime_error("Unsupported fastchess event format.");
                                expected = event.value(QStringLiteral("total_games")).toInt();
                            }
                            if (type == QStringLiteral("tournament_finished")) reason = event.value(QStringLiteral("reason")).toString();
                            if (type == QStringLiteral("game_finished")) {
                                const int id = event.value(QStringLiteral("game")).toInt();
                                reportedResults.insert(id);
                                pendingResults.remove(id);
                            }
                            events.append(event);
                        });
                        if (!events.isEmpty()) QMetaObject::invokeMethod(this, [this, events = std::move(events)] { emit eventsReady(events); }, Qt::QueuedConnection);
                        pgn.read([&](QByteArray batch, QList<FinishedPgn::Game> games) {
                            const int count = static_cast<int>(games.size());
                            for (auto& game : games) {
                                if (!reportedResults.contains(game.id)) pendingResults.insert(game.id, std::move(game));
                            }
                            QMetaObject::invokeMethod(this, [this, batch = std::move(batch), count] { emit gamesReady(batch, count); }, Qt::QueuedConnection);
                        });
                    };
                    while (process.state() != QProcess::NotRunning && !stop.stop_requested()) {
                        process.waitForReadyRead(120);
                        update();
                    }
                    if (stop.stop_requested() && process.state() != QProcess::NotRunning) {
#ifdef _WIN32
                        job.stop();
#else
                        ::kill(-static_cast<pid_t>(process.processId()), SIGKILL);
#endif
                        process.waitForFinished(3000);
                    }
                    update();
                    // A stop can land after a PGN record was flushed but before its event was written.
                    QList<QJsonObject> recovered;
                    for (const auto& game : std::as_const(pendingResults)) {
                        recovered.append(QJsonObject{{QStringLiteral("event"), QStringLiteral("game_started")}, {QStringLiteral("game"), game.id},
                            {QStringLiteral("white"), game.white}, {QStringLiteral("black"), game.black}});
                        recovered.append(QJsonObject{{QStringLiteral("event"), QStringLiteral("game_finished")}, {QStringLiteral("game"), game.id},
                            {QStringLiteral("result"), game.result}});
                    }
                    if (!recovered.isEmpty()) QMetaObject::invokeMethod(this, [this, recovered = std::move(recovered)] { emit eventsReady(recovered); }, Qt::QueuedConnection);
                    if (!stop.stop_requested() && (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
                        reason != QStringLiteral("completed") || pgn.count() != expected || expected == 0)) {
                        error = tr("Fastchess ended before all games were recorded. See the run log for details.");
                    }
                }
                complete(stop.stop_requested(), error);
            } catch (const std::exception& error) {
                complete(stop.stop_requested(), QString::fromUtf8(error.what()));
            }
        });
    } catch (const std::exception& error) {
        complete(false, QString::fromUtf8(error.what()));
    }
}

void FastchessProcess::stop() { worker_.request_stop(); }

}
