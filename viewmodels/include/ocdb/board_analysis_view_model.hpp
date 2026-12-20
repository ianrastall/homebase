#pragma once

#include <ocdb/stockfish_process.hpp>

#include <optional>

namespace ocdb {

class GamePreviewViewModel;

class BoardAnalysisViewModel final : public QObject {
    Q_OBJECT
public:
    explicit BoardAnalysisViewModel(GamePreviewViewModel& board, QObject* parent = nullptr);

    [[nodiscard]] bool live() const;
    [[nodiscard]] bool busy() const;
    [[nodiscard]] bool canStart() const;
    [[nodiscard]] bool canAnalyzeGame() const;
    [[nodiscard]] bool canCancel() const;
    [[nodiscard]] const QString& status() const { return status_; }
    [[nodiscard]] const QList<services::EngineLine>& lines() const { return lines_; }
    [[nodiscard]] std::optional<services::EngineEvaluation> evaluation() const;
    [[nodiscard]] int total() const { return total_; }
    [[nodiscard]] int completed() const { return completed_; }
    [[nodiscard]] const QString& executableOverride() const { return executable_; }

    void setExecutable(const QString& path);
    void setMultiPv(int count);
    void toggleLive();
    void analyzeGame(int depth);
    void cancel();

signals:
    void changed();
    void saveRequested();

private:
    enum class Mode { idle, live, stopping, game, saving };
    struct PendingGame { int depth; quint64 revision; };
    void refreshBoard();
    void beginGame(int depth);
    void finish(const QString& error, bool cancelled, const QList<services::EngineMark>& marks);
    [[nodiscard]] QString executable() const;

    GamePreviewViewModel& board_;
    services::StockfishProcess engine_;
    services::EnginePosition position_;
    QList<services::EngineLine> lines_;
    QString executable_;
    QString status_;
    QString stopStatus_;
    Mode mode_ = Mode::idle;
    quint64 liveTicket_ = 0;
    quint64 gameRevision_ = 0;
    std::optional<PendingGame> pendingGame_;
    int multiPv_ = 3;
    int completed_ = 0;
    int total_ = 0;
};

}
