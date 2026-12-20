#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <deque>
#include <filesystem>
#include <memory>
#include <thread>
#include <vector>

namespace chesscore { struct GameSource; }

namespace ocdb {

class GameCatalogViewModel;
class GamePreviewViewModel;
class OpeningTreeViewModel;
class RatingsViewModel;
class CrosstableViewModel;
struct RatingOptions;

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
    enum class Window { Databases, Database, Board, EngineTournaments, OpeningBooks, PgnTools, PgnSource };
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
    [[nodiscard]] GameCatalogViewModel& catalog() const { return *catalog_; }
    [[nodiscard]] GamePreviewViewModel& gamePreview() const { return *preview_; }
    [[nodiscard]] GamePreviewViewModel& boardGame() const { return *boardGame_; }
    [[nodiscard]] OpeningTreeViewModel& openingTree() const { return *openingTree_; }
    [[nodiscard]] RatingsViewModel& ratings() const { return *ratings_; }
    [[nodiscard]] CrosstableViewModel& crosstable() const { return *crosstable_; }
    [[nodiscard]] bool canProcessPlayerNames() const;
    // Rates the games that the Games tab lists, after its filter.
    void calculateRatings(const RatingOptions& options);
    void queueTournamentGames(const QString& run, const QByteArray& pgn, int games);
    static constexpr quint64 pageSize = 200;

public slots:
    void openWindow(Window window);
    void openPgnSource(const QString& file);
    void openInPgnTools(const QStringList& files);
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
    void clearGameTableFilters();
    void cancelGameTableWork();
    void previewGame(int row);
    void openGameOnBoard(int row);
    void openGameOnBoard(const chesscore::GameSource& source, quint64 game, const std::string& positionKey = {});
    void resolveBoardReplacement(bool discard);
    void saveBoardGame();
    void deleteDatabase(const QString& directory);
    void writePlayerNameTemplate(const QString& destination);
    void normalizePlayerNames(const QString& destination);
    void normalizePlayerNames(const QString& names, const QString& destination);

signals:
    void windowRequested(Window window);
    void pgnSourceRequested(const QString& file);
    void pgnToolsRequested(const QStringList& files);
    void importingChanged(bool importing);
    void importFinished(bool ok, const QString& message);
    void jobStarted(const QString& message);
    void importProgress(quint64 games, quint64 bytes, quint64 total, qint64 elapsedMs);
    void clipbaseChanged(quint64 games);
    void gameTablePageReady(quint64 first, const QList<QStringList>& rows, const QString& error);
    void clipbaseOutputFinished(bool ok, const QString& message);
    void databaseReady(const QString& directory, quint64 games);
    void databaseRemoved(const QString& directory);
    void gameTableSource(const QString& title, quint64 games, quint64 sourceGames);
    void gameTableBusy(bool busy, GameTableWork work);
    void gameTableScan(quint64 scanned, quint64 total, GameTableWork work);
    void gameTableOrder(int column, bool descending);
    void gameTableFilter(const QString& player, const QString& event, const QString& year, const QString& scope);
    void gameTableRequested();
    void boardReplacementRequested();
    void tournamentGamesImported(const QString& run, int games, const QString& error);

private:
    struct ClipBatch {
        std::filesystem::path path;
        quint64 games;
    };

    struct TournamentPgn {
        QString run;
        QByteArray text;
        int games;
    };

    void startImport(const QString& source, const QString& destination, PgnTextEncoding encoding, bool clipbase);
    void writeClipbase(const QString& destination, bool asPgn);
    void appendClipbaseBatch(const QString& destination, quint64 games);
    void importTournamentGames();
    void refreshTournamentClipbase();
    void requestGameTable(quint64 first, const QString& open = {}, bool switchToClipbase = false);
    void runGameTableRequest();
    void runPlayerNameJob(const QString& names, const QString& destination);

    struct GameTableState;

    QTemporaryDir clipbase_;
    std::vector<ClipBatch> batches_;
    std::deque<TournamentPgn> tournamentPgn_;
    bool tournamentImportScheduled_ = false;
    quint64 clipbaseGames_ = 0;
    std::unique_ptr<GameTableState> gameTable_;
    std::unique_ptr<GameCatalogViewModel> catalog_;
    std::unique_ptr<GamePreviewViewModel> preview_;
    std::unique_ptr<GamePreviewViewModel> boardGame_;
    std::unique_ptr<OpeningTreeViewModel> openingTree_;
    std::unique_ptr<RatingsViewModel> ratings_;
    std::unique_ptr<CrosstableViewModel> crosstable_;
    QString deletingDatabase_;
    bool importing_ = false;
    std::jthread pageWorker_;
    std::jthread importWorker_;
};

}
