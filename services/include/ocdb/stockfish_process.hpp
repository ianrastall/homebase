#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

#include <memory>
#include <thread>

namespace ocdb::services {

struct EnginePosition {
    QByteArray fen;
    QByteArray historyFen;
    QByteArray moves;
    bool whiteToMove = true;
    bool chess960 = false;

    bool operator==(const EnginePosition&) const = default;
};

struct EnginePly {
    QByteArray fen;
    QByteArray move;
    bool whiteToMove;
};

struct EngineGame {
    QList<EnginePly> positions;
    bool chess960 = false;
};

struct EngineEvaluation {
    QString score;
    int whiteShare = 50;
};

struct EngineLine {
    int rank;
    int depth;
    quint64 nodesPerSecond;
    EngineEvaluation evaluation;
    QString notation;
};

struct EngineMark {
    QString score;
    int depth;
    int nag;
};

class StockfishProcess final : public QObject {
    Q_OBJECT
public:
    explicit StockfishProcess(QObject* parent = nullptr);
    ~StockfishProcess() override;

    void startLive(const QString& executable, const EnginePosition& position, int multiPv, quint64 ticket);
    void updateLive(const EnginePosition& position, int multiPv, quint64 ticket);
    void analyze(const QString& executable, EngineGame game, int depth);
    void stop();

signals:
    void linesReady(quint64 ticket, const QList<EngineLine>& lines);
    void progress(int completed, int total);
    void finished(const QString& error, bool cancelled, const QList<EngineMark>& marks);

private:
    struct LiveRequests;
    void complete(QString error, bool cancelled, QList<EngineMark> marks = {});

    std::shared_ptr<LiveRequests> live_;
    std::jthread worker_;
    bool running_ = false;
};

}
