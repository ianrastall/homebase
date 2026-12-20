#pragma once

#include <QProcess>
#include <QStringList>

#include <ocdb/staging_folder.hpp>

#include <functional>
#include <memory>
#include <stop_token>
#include <thread>

namespace ocdb::services {

struct PgnExtractJob {
    enum class Split { None, GameCount, EcoLetter, EcoGroup, EcoCode };

    QString executable;
    QStringList sources; // PGN files and .ocdb folders.
    QString output;      // A new PGN file, or a new folder when splitting.

    // Text matches any part of a tag and is case-sensitive.
    QString player;
    QString event;
    QString eco;
    QString result;
    int firstYear = 0;
    int lastYear = 0;
    int minimumRating = 0; // Both players.
    int minimumMoves = 0;
    int maximumMoves = 0;

    bool separateSameMoves = false;
    bool fixResults = false;
    bool classify = false;
    bool removeComments = false;
    bool removeVariations = false;
    bool removeGlyphs = false;
    bool sevenTagsOnly = false;

    Split split = Split::None;
    int gamesPerFile = 10'000;

    [[nodiscard]] bool filtered() const;
};

struct PgnExtractResult {
    QString output;
    QString sameMovesFile;
    QString reportFile;
    quint64 read = 0;
    quint64 written = 0;
    quint64 sameMoves = 0;
    int files = 0;

    [[nodiscard]] quint64 excluded() const { return read - written - sameMoves; }
};

// Runs pgn-extract in a staging folder beside the output and publishes complete files only.
class PgnExtractProcess final : public QObject {
    Q_OBJECT

public:
    explicit PgnExtractProcess(QObject* parent = nullptr);
    ~PgnExtractProcess() override;

    [[nodiscard]] bool running() const { return staging_ != nullptr; }
    [[nodiscard]] static QString problem(const PgnExtractJob& job);
    [[nodiscard]] static QStringList arguments(const PgnExtractJob& job);
    [[nodiscard]] static QByteArray criteria(const PgnExtractJob& job);

    void start(const PgnExtractJob& job);
    void cancel();

signals:
    void progress(const QString& phase, quint64 games);
    void finished(const QString& error, const PgnExtractResult& result);

private:
    void runWorker(std::function<QString(std::stop_token)> work, std::function<void()> next);
    void launch();
    void readErrors();
    void processFinished(int code, QProcess::ExitStatus status);
    void publish();
    void complete(const QString& error);

    PgnExtractJob job_;
    PgnExtractResult result_;
    std::unique_ptr<StagingFolder> staging_;
    QProcess process_;
    QByteArray pendingErrors_;
    QString errors_;
    bool cancelled_ = false;
    std::jthread worker_;
};

}
