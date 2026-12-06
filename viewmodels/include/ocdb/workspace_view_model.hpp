#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <filesystem>
#include <memory>
#include <thread>
#include <vector>

namespace ocdb {

struct GameTableColumn {
    QString tag;
    QString title;
    bool initiallyVisible;
};

class WorkspaceViewModel final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool importing READ importing NOTIFY importingChanged)

public:
    enum class Window { Databases, Database, Board, EngineTournaments, OpeningBooks };
    Q_ENUM(Window)
    enum class PgnTextEncoding { utf8, latin1, mixed_utf8_windows1252 };
    Q_ENUM(PgnTextEncoding)
    enum class GameTableWork { Loading, Sorting, Filtering };
    Q_ENUM(GameTableWork)

    explicit WorkspaceViewModel(QObject* parent = nullptr);
    ~WorkspaceViewModel() override;

    [[nodiscard]] QString version() const;
    [[nodiscard]] bool importing() const noexcept { return importing_; }
    [[nodiscard]] quint64 clipbaseGames() const noexcept { return clipbaseGames_; }
    [[nodiscard]] static QList<GameTableColumn> gameTableColumns();
    static constexpr quint64 pageSize = 200;

public slots:
    void openWindow(Window window);
    void importPgn(const QString& source, const QString& destination, PgnTextEncoding encoding);
    void importToClipbase(const QString& source, PgnTextEncoding encoding);
    void cancelImport();
    void saveClipbase(const QString& destination);
    void exportClipbase(const QString& destination);
    void loadGameTablePage(quint64 first);
    void showClipbase();
    void openGameDatabase(const QString& directory);
    void sortGameTable(int column, bool descending);
    void filterGameTable(const QString& player, const QString& event, const QString& year);
    void cancelGameTableWork();

signals:
    void windowRequested(Window window);
    void importingChanged(bool importing);
    void importFinished(bool ok, const QString& message);
    void jobStarted(const QString& message);
    void importProgress(quint64 games, quint64 bytes, quint64 total, qint64 elapsedMs);
    void clipbaseChanged(quint64 games);
    void gameTablePageReady(quint64 first, const QList<QStringList>& rows, const QString& error);
    void clipbaseOutputFinished(bool ok, const QString& message);
    void gameTableSource(const QString& title, quint64 games, quint64 sourceGames);
    void gameTableBusy(bool busy, GameTableWork work);
    void gameTableScan(quint64 scanned, quint64 total, GameTableWork work);
    void gameTableOrder(int column, bool descending);
    void gameTableFilter(const QString& player, const QString& event, const QString& year);

private:
    struct ClipBatch {
        std::filesystem::path path;
        quint64 games;
    };

    void startImport(const QString& source, const QString& destination, PgnTextEncoding encoding, bool clipbase);
    void writeClipbase(const QString& destination, bool asPgn);
    void requestGameTable(quint64 first, const QString& open = {}, bool switchToClipbase = false);
    void refreshClipbaseAfterImport();
    void runGameTableRequest();

    struct GameTableState;

    QTemporaryDir clipbase_;
    std::vector<ClipBatch> batches_;
    quint64 clipbaseGames_ = 0;
    std::unique_ptr<GameTableState> gameTable_;
    bool importing_ = false;
    std::jthread pageWorker_;
    std::jthread importWorker_;
};

}
