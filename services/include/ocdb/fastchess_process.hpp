#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

#include <thread>

namespace ocdb::services {

struct TournamentEngine {
    QString name;
    QString executable;
};

struct TournamentSetup {
    QList<TournamentEngine> engines;
    int baseMilliseconds = 10000;
    int incrementMilliseconds = 100;
    int rounds = 2;
    int concurrency = 1;
};

class FastchessProcess final : public QObject {
    Q_OBJECT
public:
    explicit FastchessProcess(QObject* parent = nullptr);
    ~FastchessProcess() override;

    void start(const QString& executable, const QString& outputRoot, const TournamentSetup& setup);
    void stop();

signals:
    void directoryReady(const QString& path);
    void eventsReady(const QList<QJsonObject>& events);
    void outputReady(const QString& lines);
    void gamesReady(const QByteArray& pgn, int count);
    void finished(bool cancelled, const QString& error);

private:
    std::jthread worker_;
    bool running_ = false;
};

}
