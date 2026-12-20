#include <ocdb/board_analysis_view_model.hpp>
#include <ocdb/game_preview_view_model.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QSettings>

#include <algorithm>
#include <utility>

namespace ocdb {

BoardAnalysisViewModel::BoardAnalysisViewModel(GamePreviewViewModel& board, QObject* parent)
    : QObject(parent), board_(board), executable_(QSettings().value(QStringLiteral("engine/stockfishPath")).toString())
{
    using Board = GamePreviewViewModel;
    using Engine = services::StockfishProcess;
    connect(&board_, &Board::gameChanged, this, &BoardAnalysisViewModel::refreshBoard);
    connect(&board_, &Board::positionChanged, this, &BoardAnalysisViewModel::refreshBoard);
    connect(&board_, &Board::editorChanged, this, &BoardAnalysisViewModel::refreshBoard);
    connect(&board_, &Board::saveStatus, this, [this](const QString& message) {
        if (mode_ != Mode::saving) return;
        status_ = message;
        if (!board_.saving()) mode_ = Mode::idle;
        emit changed();
    });
    connect(&engine_, &Engine::linesReady, this, [this](quint64 ticket, const auto& lines) {
        if (!live() || ticket != liveTicket_) return;
        lines_ = lines;
        status_ = !lines.isEmpty() && lines.front().notation.isEmpty() ? tr("Final position") : QString{};
        emit changed();
    });
    connect(&engine_, &Engine::progress, this, [this](int completed, int total) {
        if (mode_ != Mode::game) return;
        completed_ = completed;
        total_ = total;
        emit changed();
    });
    connect(&engine_, &Engine::finished, this, &BoardAnalysisViewModel::finish);
}

bool BoardAnalysisViewModel::live() const { return mode_ == Mode::live; }
bool BoardAnalysisViewModel::busy() const { return mode_ != Mode::idle; }
bool BoardAnalysisViewModel::canStart() const { return mode_ == Mode::idle && board_.editorReady(); }
bool BoardAnalysisViewModel::canAnalyzeGame() const
{
    return (mode_ == Mode::idle || live()) && board_.hasMainLine() && !board_.saving();
}
bool BoardAnalysisViewModel::canCancel() const { return mode_ == Mode::game; }

QString BoardAnalysisViewModel::executable() const
{
    return executable_.isEmpty() ? QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("stockfish.exe")) : executable_;
}

void BoardAnalysisViewModel::setExecutable(const QString& path)
{
    if (busy()) return;
    executable_ = path;
    status_.clear();
    QSettings().setValue(QStringLiteral("engine/stockfishPath"), executable_);
    emit changed();
}

std::optional<services::EngineEvaluation> BoardAnalysisViewModel::evaluation() const
{
    if (live() && !lines_.isEmpty() && lines_.front().rank == 1) return lines_.front().evaluation;
    return board_.savedEvaluation();
}

void BoardAnalysisViewModel::refreshBoard()
{
    if (live()) {
        const auto position = board_.enginePosition();
        if (position != position_) {
            position_ = position;
            lines_.clear();
            status_ = position.fen.isEmpty() ? tr("Waiting for a game") : tr("Analyzing position…");
            engine_.updateLive(position_, multiPv_, ++liveTicket_);
        }
    } else if (mode_ == Mode::game && board_.editRevision() != gameRevision_) {
        stopStatus_ = tr("The game changed. Analysis cancelled.");
        mode_ = Mode::stopping;
        engine_.stop();
    }
    emit changed();
}

void BoardAnalysisViewModel::setMultiPv(int count)
{
    count = std::clamp(count, 1, 8);
    if (count == multiPv_) return;
    multiPv_ = count;
    if (live()) {
        lines_.clear();
        status_ = tr("Analyzing position…");
        engine_.updateLive(position_, multiPv_, ++liveTicket_);
        emit changed();
    }
}

void BoardAnalysisViewModel::toggleLive()
{
    if (live()) { cancel(); return; }
    if (!canStart()) return;
    mode_ = Mode::live;
    position_ = board_.enginePosition();
    status_ = tr("Starting Stockfish…");
    engine_.startLive(executable(), position_, multiPv_, ++liveTicket_);
    emit changed();
}

void BoardAnalysisViewModel::analyzeGame(int depth)
{
    if (!canAnalyzeGame()) return;
    if (live()) {
        pendingGame_ = PendingGame{depth, board_.editRevision()};
        cancel();
    } else beginGame(depth);
}

void BoardAnalysisViewModel::beginGame(int depth)
{
    if (!canAnalyzeGame()) return;
    auto game = board_.engineGame();
    mode_ = Mode::game;
    gameRevision_ = board_.editRevision();
    completed_ = 0;
    total_ = static_cast<int>(game.positions.size());
    status_ = tr("Analyzing main line…");
    engine_.analyze(executable(), std::move(game), depth);
    emit changed();
}

void BoardAnalysisViewModel::cancel()
{
    if (!live() && mode_ != Mode::game) {
        if (mode_ == Mode::stopping) pendingGame_.reset();
        return;
    }
    mode_ = Mode::stopping;
    status_ = tr("Stopping Stockfish…");
    stopStatus_ = tr("Analysis stopped.");
    lines_.clear();
    engine_.stop();
    emit changed();
}

void BoardAnalysisViewModel::finish(const QString& error, bool cancelled, const QList<services::EngineMark>& marks)
{
    const bool completedGame = mode_ == Mode::game && !cancelled && error.isEmpty();
    mode_ = Mode::idle;
    lines_.clear();
    total_ = completed_ = 0;
    if (const auto pending = std::exchange(pendingGame_, std::nullopt)) {
        if (canAnalyzeGame() && pending->revision == board_.editRevision()) beginGame(pending->depth);
        else {
            status_ = tr("The game changed before analysis started.");
            emit changed();
        }
        return;
    }
    if (completedGame) {
        mode_ = Mode::saving;
        const auto result = board_.applyAnalysis(gameRevision_, marks);
        if (result == GamePreviewViewModel::AnalysisResult::applied) {
            status_ = tr("Saving analyzed game…");
            emit saveRequested();
            if (!board_.saving() && mode_ == Mode::saving) {
                mode_ = Mode::idle;
                status_ = tr("Analysis is ready. Use Save Game to write it to the database.");
            }
        } else {
            mode_ = Mode::idle;
            status_ = result == GamePreviewViewModel::AnalysisResult::unchanged ? tr("The game already contains this analysis.")
                : tr("The game changed before analysis could be applied.");
        }
    } else if (cancelled) status_ = std::exchange(stopStatus_, {});
    else status_ = tr("Stockfish stopped. %1").arg(error);
    emit changed();
}

}
