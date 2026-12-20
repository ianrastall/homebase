#pragma once

#include <ocdb/syzygy_files.hpp>

#include <QHash>
#include <QObject>
#include <QStringList>

#include <memory>

namespace ocdb {

class GamePreviewViewModel;
class LatestTask;

struct SyzygyMove {
    QString notation;
    QString outcome;
    int from;
    int to;
    char promotion;
};

class BoardSyzygyViewModel final : public QObject {
    Q_OBJECT

public:
    BoardSyzygyViewModel(GamePreviewViewModel& board, QObject* parent = nullptr);
    ~BoardSyzygyViewModel() override;

    [[nodiscard]] const QList<SyzygyMove>& moves() const { return moves_; }
    [[nodiscard]] const QString& status() const { return status_; }
    [[nodiscard]] const QString& directory() const { return directory_; }
    [[nodiscard]] const QString& fileStatus() const { return fileStatus_; }
    [[nodiscard]] const QHash<QString, qint64>& localFiles() const { return localFiles_; }
    [[nodiscard]] qint64 received() const { return received_; }
    [[nodiscard]] qint64 total() const { return total_; }
    [[nodiscard]] bool downloading() const { return downloading_; }
    [[nodiscard]] bool busy() const { return downloading_ || scanning_; }
    [[nodiscard]] bool canUseMoves() const;
    [[nodiscard]] QStringList positionFiles() const;
    void setActive(bool active);
    void playMove(int row);
    void setDirectory(const QString& directory);
    void refreshFiles();
    void download(const QStringList& names);
    void cancelDownload();
    void deleteFiles(const QStringList& names);

signals:
    void positionUpdated();
    void filesUpdated();
    void transferUpdated();

private:
    void refreshPosition(bool force = false);
    void scan(QStringList remove = {});

    GamePreviewViewModel& board_;
    QString directory_;
    QByteArray fen_;
    bool chess960_ = false;
    bool active_ = false;
    QString status_;
    QString fileStatus_;
    QString transferStatus_;
    QList<SyzygyMove> moves_;
    QHash<QString, qint64> localFiles_;
    qint64 received_ = 0;
    qint64 total_ = 0;
    bool downloading_ = false;
    bool scanning_ = false;
    services::SyzygyDownload downloader_;
    std::unique_ptr<LatestTask> filesTask_;
    std::unique_ptr<LatestTask> probeTask_;
};

}
