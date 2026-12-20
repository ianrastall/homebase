#include <ocdb/stockfish_process.hpp>

#include <chesscore/uci.hpp>

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>

#include <algorithm>
#include <mutex>
#include <optional>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ocdb::services {
namespace {

using chesscore::EngineScore;

struct Cancelled {};

void checkStop(std::stop_token stop)
{
    if (stop.stop_requested()) throw Cancelled{};
}

std::string_view bytes(const QByteArray& value)
{
    return {value.constData(), static_cast<std::size_t>(value.size())};
}

class Session {
public:
    explicit Session(std::stop_token stop) : stop_(stop) {}

    void launch(const QString& executable)
    {
        const QFileInfo engine(executable);
        if (!engine.isFile()) throw std::runtime_error("Stockfish was not found. Choose a Stockfish executable in Analysis.");
        process_.setWorkingDirectory(engine.absolutePath());
#ifdef _WIN32
        process_.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) { args->flags |= CREATE_NO_WINDOW; });
#endif
        process_.start(engine.absoluteFilePath(), {});
        QDeadlineTimer deadline(5000);
        while (process_.state() == QProcess::Starting && !deadline.hasExpired()) {
            checkStop(stop_);
            process_.waitForStarted(25);
        }
        if (process_.state() != QProcess::Running) throw std::runtime_error(process_.errorString().toStdString());
        send("uci");
        waitFor("uciok", 12000);
        send("setoption name Threads value 2");
        send("setoption name Hash value 64");
    }

    ~Session()
    {
        if (process_.state() == QProcess::NotRunning) return;
        process_.write("quit\n");
        if (!process_.waitForFinished(250)) {
            process_.kill();
            process_.waitForFinished(1000);
        }
    }

    void send(QByteArray command)
    {
        checkStop(stop_);
        command += '\n';
        if (process_.write(command) != command.size()) throw std::runtime_error("could not send a command to Stockfish");
    }

    void configure(bool chess960, int multiPv)
    {
        send(chess960 ? "setoption name UCI_Chess960 value true" : "setoption name UCI_Chess960 value false");
        send("setoption name MultiPV value " + QByteArray::number(multiPv));
        send("isready");
        waitFor("readyok", 12000);
    }

    QByteArray line()
    {
        checkStop(stop_);
        if (!output_.contains('\n')) {
            process_.waitForReadyRead(25);
            output_ += process_.readAllStandardOutput();
            error_ = (error_ + process_.readAllStandardError()).right(2048);
        }
        const auto end = output_.indexOf('\n');
        if (end < 0) {
            if (output_.size() > 1024 * 1024) throw std::runtime_error("Stockfish produced an oversized output line");
            if (process_.state() == QProcess::NotRunning) {
                throw std::runtime_error(error_.isEmpty() ? "Stockfish stopped unexpectedly" : error_.trimmed().toStdString());
            }
            return {};
        }
        auto line = output_.left(end).trimmed();
        output_.remove(0, end + 1);
        if (line.startsWith("info string CRITICAL ERROR")) throw std::runtime_error(line.toStdString());
        return line;
    }

    void waitFor(const QByteArray& response, int milliseconds)
    {
        QDeadlineTimer deadline(milliseconds);
        while (!deadline.hasExpired()) {
            if (line().startsWith(response)) return;
        }
        throw std::runtime_error("Stockfish did not respond in time");
    }

private:
    std::stop_token stop_;
    QProcess process_;
    QByteArray output_;
    QByteArray error_;
};

QByteArray positionCommand(const QByteArray& historyFen, const QByteArray& moves)
{
    auto command = "position fen " + historyFen;
    if (!moves.isEmpty()) command += " moves " + moves;
    return command;
}

struct SearchResult {
    EngineScore score;
    int depth;
    QByteArray move;
};

SearchResult evaluate(Session& engine, const QByteArray& position, int depth, const QByteArray& move = {})
{
    engine.send(position);
    auto go = "go depth " + QByteArray::number(depth);
    if (!move.isEmpty()) go += " searchmoves " + move;
    engine.send(go);
    std::optional<SearchResult> result;
    QDeadlineTimer deadline(120000);
    while (!deadline.hasExpired()) {
        const auto line = engine.line();
        if (line.startsWith("bestmove ")) {
            if (!result) throw std::runtime_error("Stockfish returned no evaluation for a position");
            result->move = line.mid(9).split(' ').front();
            return *result;
        }
        const auto info = chesscore::parse_uci_info(bytes(line));
        if (info && !info->bounded && info->multipv == 1) result = SearchResult{info->score, info->depth, {}};
    }
    throw std::runtime_error("Stockfish reached the two-minute limit for a position. Try a lower depth.");
}

QList<EngineMark> analyzeGame(Session& engine, const EngineGame& game, int depth, const auto& progress)
{
    engine.configure(game.chess960, 1);
    engine.send("ucinewgame");
    engine.send("isready");
    engine.waitFor("readyok", 12000);
    QList<EngineMark> marks;
    marks.reserve(game.positions.size());
    auto historyFen = game.positions.front().fen;
    QByteArray moves;
    int nag = 0;
    const int total = static_cast<int>(game.positions.size());
    QElapsedTimer notify;
    notify.start();
    for (int index = 0; index < total; ++index) {
        const auto& ply = game.positions[index];
        const auto command = positionCommand(historyFen, moves);
        const auto best = evaluate(engine, command, depth);
        const auto score = chesscore::white_score(best.score, ply.whiteToMove);
        marks.append({QString::fromStdString(chesscore::evaluation_text(score)), best.depth, nag});
        if (index + 1 == total) break;
        if (notify.elapsed() >= 75) {
            progress(index + 1, total);
            notify.restart();
        }
        const auto& next = game.positions[index + 1];
        nag = 0;
        if (next.move == "0000") {
            historyFen = next.fen;
            moves.clear();
        } else {
            if (best.move != next.move) {
                const auto played = evaluate(engine, command, depth, next.move);
                if (played.move != next.move) throw std::runtime_error("Stockfish could not evaluate the recorded move");
                nag = chesscore::move_quality_nag(best.score, played.score);
            }
            if (!moves.isEmpty()) moves += ' ';
            moves += next.move;
        }
    }
    progress(total, total);
    return marks;
}

struct LiveSearch {
    EnginePosition position;
    int multiPv;
    quint64 ticket;
};

struct Candidate {
    EngineScore score;
    int depth;
    quint64 nodesPerSecond;
    QByteArray pv;
};

}

struct StockfishProcess::LiveRequests {
    std::mutex mutex;
    LiveSearch latest;

    [[nodiscard]] std::optional<LiveSearch> after(std::optional<quint64> ticket)
    {
        const std::lock_guard lock(mutex);
        if (ticket == latest.ticket) return {};
        return latest;
    }
};

StockfishProcess::StockfishProcess(QObject* parent) : QObject(parent) {}
StockfishProcess::~StockfishProcess() { stop(); }

void StockfishProcess::startLive(const QString& executable, const EnginePosition& position, int multiPv, quint64 ticket)
{
    if (running_) return;
    live_ = std::make_shared<LiveRequests>();
    live_->latest = {position, std::clamp(multiPv, 1, 8), ticket};
    running_ = true;
    try {
        worker_ = std::jthread([this, executable, requests = live_](std::stop_token stop) {
            try {
                Session engine(stop);
                engine.launch(executable);
                std::optional<LiveSearch> active;
                QList<std::optional<Candidate>> candidates;
                bool changed = false;
                bool searching = false;
                QElapsedTimer publish;
                publish.start();
                while (true) {
                    checkStop(stop);
                    if (const auto latest = requests->after(active ? std::optional(active->ticket) : std::nullopt)) {
                        if (searching) {
                            engine.send("stop");
                            engine.waitFor("bestmove ", 5000);
                        }
                        active = latest;
                        candidates.clear();
                        candidates.resize(active->multiPv);
                        changed = false;
                        searching = !active->position.fen.isEmpty();
                        if (searching) {
                            engine.configure(active->position.chess960, active->multiPv);
                            engine.send(positionCommand(active->position.historyFen, active->position.moves));
                            engine.send("go infinite");
                        }
                    }
                    const auto line = engine.line();
                    if (line.startsWith("bestmove ")) searching = false;
                    const auto info = chesscore::parse_uci_info(bytes(line));
                    if (info && !info->bounded && info->multipv <= candidates.size()) {
                        candidates[info->multipv - 1] = Candidate{info->score, info->depth, info->nodes_per_second,
                            QByteArray(info->pv.data(), static_cast<qsizetype>(info->pv.size()))};
                        changed = true;
                    }
                    if (changed && (publish.elapsed() >= 70 || !searching)) {
                        QList<EngineLine> lines;
                        for (int index = 0; index < candidates.size(); ++index) {
                            const auto& candidate = candidates[index];
                            if (!candidate) continue;
                            const auto score = chesscore::white_score(candidate->score, active->position.whiteToMove);
                            lines.append({index + 1, candidate->depth, candidate->nodesPerSecond,
                                {QString::fromStdString(chesscore::evaluation_text(score)), chesscore::white_evaluation_share(score)},
                                QString::fromStdString(chesscore::format_uci_pv(bytes(active->position.fen), active->position.chess960, bytes(candidate->pv)))});
                        }
                        QMetaObject::invokeMethod(this, [this, ticket = active->ticket, lines = std::move(lines)] { emit linesReady(ticket, lines); },
                            Qt::QueuedConnection);
                        publish.restart();
                        changed = false;
                    }
                }
            } catch (const Cancelled&) {
                complete({}, true);
            } catch (const std::exception& error) {
                complete(QString::fromUtf8(error.what()), stop.stop_requested());
            }
        });
    } catch (const std::exception& error) {
        complete(QString::fromUtf8(error.what()), false);
    }
}

void StockfishProcess::updateLive(const EnginePosition& position, int multiPv, quint64 ticket)
{
    if (!live_) return;
    const std::lock_guard lock(live_->mutex);
    live_->latest = {position, std::clamp(multiPv, 1, 8), ticket};
}

void StockfishProcess::analyze(const QString& executable, EngineGame game, int depth)
{
    if (running_ || game.positions.isEmpty()) return;
    running_ = true;
    try {
        worker_ = std::jthread([this, executable, game = std::move(game), depth = std::clamp(depth, 1, 24)](std::stop_token stop) {
            try {
                auto marks = [&] {
                    Session engine(stop);
                    engine.launch(executable);
                    return analyzeGame(engine, game, depth, [this](int completed, int total) {
                        QMetaObject::invokeMethod(this, [this, completed, total] { emit progress(completed, total); }, Qt::QueuedConnection);
                    });
                }();
                checkStop(stop);
                complete({}, false, std::move(marks));
            } catch (const Cancelled&) {
                complete({}, true);
            } catch (const std::exception& error) {
                complete(QString::fromUtf8(error.what()), stop.stop_requested());
            }
        });
    } catch (const std::exception& error) {
        complete(QString::fromUtf8(error.what()), false);
    }
}

void StockfishProcess::stop() { worker_.request_stop(); }

void StockfishProcess::complete(QString error, bool cancelled, QList<EngineMark> marks)
{
    QMetaObject::invokeMethod(this, [this, error = std::move(error), cancelled, marks = std::move(marks)] {
        running_ = false;
        live_.reset();
        const bool stopped = cancelled || worker_.get_stop_token().stop_requested();
        emit finished(error, stopped, stopped ? QList<EngineMark>{} : marks);
    }, Qt::QueuedConnection);
}

}
