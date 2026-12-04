#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <filesystem>
#include <thread>
#include <vector>

namespace ocdb {

class WorkspaceViewModel final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool importing READ importing NOTIFY importingChanged)

public:
    enum class Window { Databases, Database, Board, EngineTournaments, OpeningBooks };
    Q_ENUM(Window)
    enum class PgnTextEncoding { utf8, latin1, mixed_utf8_windows1252 };
    Q_ENUM(PgnTextEncoding)

    explicit WorkspaceViewModel(QObject* parent = nullptr);
    ~WorkspaceViewModel() override;

    [[nodiscard]] QString version() const;
    [[nodiscard]] bool importing() const noexcept { return importing_; }
    [[nodiscard]] quint64 clipbaseGames() const noexcept { return clipbaseGames_; }
    static constexpr quint64 pageSize = 200;

public slots:
    void openWindow(Window window);
    void importPgn(const QString& source, const QString& destination, PgnTextEncoding encoding);
    void importToClipbase(const QString& source, PgnTextEncoding encoding);
    void cancelImport();
    void saveClipbase(const QString& destination);
    void exportClipbase(const QString& destination);
    void loadClipbasePage(quint64 first);

signals:
    void windowRequested(Window window);
    void importingChanged(bool importing);
    void importFinished(bool ok, const QString& message);
    void jobStarted(const QString& message);
    void importProgress(quint64 games, quint64 bytes, quint64 total, qint64 elapsedMs);
    void clipbaseChanged(quint64 games);
    void clipbasePageReady(quint64 first, const QList<QStringList>& rows, const QString& error);
    void clipbaseOutputFinished(bool ok, const QString& message);

private:
    struct ClipBatch {
        std::filesystem::path path;
        quint64 games;
    };

    void startImport(const QString& source, const QString& destination, PgnTextEncoding encoding, bool clipbase);
    void writeClipbase(const QString& destination, bool asPgn);

    QTemporaryDir clipbase_;
    std::vector<ClipBatch> batches_;
    quint64 clipbaseGames_ = 0;
    quint64 pageRequest_ = 0;
    bool importing_ = false;
    std::jthread pageWorker_;
    std::jthread importWorker_;
};

}
