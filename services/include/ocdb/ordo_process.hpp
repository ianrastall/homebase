#pragma once

#include <QList>
#include <QProcess>

namespace ocdb::services {

struct OrdoJob {
    QString executable;
    // Holds games.pgn and receives the output. Players are named by index, and their results must connect them all both ways.
    QString folder;
    double average = 2500; // The anchor's rating when there is an anchor, otherwise the pool average.
    int anchor = -1;
    int simulations = 0;   // Ordo needs simulations to estimate error margins.
};

struct OrdoRating {
    int player = -1;
    double rating = 0;
    double error = -1; // Negative when unknown.
};

struct OrdoResult {
    QList<OrdoRating> ratings; // Best first.
    QString whiteAdvantage;
    QString drawRate;
};

class OrdoProcess final : public QObject {
    Q_OBJECT

public:
    explicit OrdoProcess(QObject* parent = nullptr);
    ~OrdoProcess() override;

    [[nodiscard]] bool running() const { return process_.state() != QProcess::NotRunning; }
    void start(const OrdoJob& job);
    // Ends the program without a finished signal.
    void stop();

signals:
    // Share of the simulations, in steps of two percent. Ordo 1.0 does not report it.
    void progress(int percent);
    void finished(const QString& error, const OrdoResult& result);

private:
    void readResult();

    QProcess process_;
    OrdoJob job_;
    QByteArray output_;
};

}
