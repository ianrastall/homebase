#include <ocdb/workspace_view_model.hpp>
#include <ocdb/crosstable_view_model.hpp>
#include <ocdb/game_catalog_view_model.hpp>
#include <ocdb/game_preview_view_model.hpp>
#include <ocdb/opening_tree_view_model.hpp>
#include <ocdb/ratings_view_model.hpp>
#include <chesscore/opening_tree.hpp>

#include <chesscore/game_table.hpp>
#include <chesscore/maintenance.hpp>
#include <chesscore/player_names.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLocale>

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <utility>

namespace ocdb {
namespace {

using Work = WorkspaceViewModel::GameTableWork;

QString absoluteDatabasePath(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

QString sentence(QString text)
{
    if (!text.isEmpty()) text[0] = text.at(0).toUpper();
    return text.endsWith(u'.') ? text : text + u'.';
}

QList<DatabaseReport::Problem> problemList(const std::vector<chesscore::DatabaseProblem>& problems)
{
    QList<DatabaseReport::Problem> list;
    list.reserve(static_cast<qsizetype>(problems.size()));
    for (const auto& problem : problems)
        list.push_back({problem.game ? std::optional<quint64>(*problem.game + 1) : std::nullopt, sentence(QString::fromUtf8(problem.message))});
    return list;
}

struct Filter {
    QString player;
    QString event;
    QString year;
    chesscore::GameScope scope;
    QString scopeLabel;

    bool operator==(const Filter&) const = default;
    bool empty() const { return player.isEmpty() && event.isEmpty() && year.isEmpty() && std::holds_alternative<std::monostate>(scope); }
};

struct Request {
    quint64 ticket = 0;
    quint64 first = 0;
    int column = -1;
    bool descending = false;
    QString title;
    QString open;
    bool switchToClipbase = false;
    Filter filter;
    std::vector<chesscore::GameSource> sources;
    std::shared_ptr<const chesscore::GameSelection> positionMatches;
    std::shared_ptr<const chesscore::GameSelection> selection;
    std::shared_ptr<const chesscore::GameOrder> order;
};

struct Result {
    quint64 games = 0;
    quint64 sourceGames = 0;
    QList<QStringList> rows;
    QString error;
    std::vector<chesscore::GameReference> references;
    std::optional<chesscore::GameSource> opened;
    bool damaged = false; // A database is there, but it does not open.
    std::shared_ptr<const chesscore::GameSelection> selection;
    std::shared_ptr<const chesscore::GameOrder> order;
};

struct BoardTarget {
    chesscore::GameSource source;
    quint64 game;
    std::string positionKey;
};

}

struct WorkspaceViewModel::GameTableState {
    std::optional<chesscore::GameSource> saved;
    QString savedTitle;
    QString displayedTitle;
    std::optional<Request> pending;
    std::shared_ptr<const chesscore::GameOrder> cachedOrder;
    std::shared_ptr<const chesscore::GameSelection> positionMatches;
    std::shared_ptr<const chesscore::GameSelection> cachedSelection;
    std::shared_ptr<const std::vector<chesscore::GameSource>> visibleSources;
    std::vector<chesscore::GameReference> visibleGames;
    std::optional<BoardTarget> boardTarget;
    QString editedDatabase;
    bool tournamentClipbaseRefresh = false;
    Filter filter;
    Filter displayedFilter;
    bool clipbaseRequested = true;
    int column = -1;
    bool descending = false;
    int displayedColumn = -1;
    bool displayedDescending = false;
    bool working = false;
    quint64 ticket = 0;
    quint64 first = 0;

    [[nodiscard]] std::optional<BoardTarget> gameAt(int row) const
    {
        if (row < 0 || static_cast<std::size_t>(row) >= visibleGames.size()) return {};
        const auto [source, game] = visibleGames[static_cast<std::size_t>(row)];
        BoardTarget target{visibleSources->at(source), game, {}};
        if (const auto* query = std::get_if<chesscore::PositionQuery>(&displayedFilter.scope)) {
            // Board-generated FENs are canonical. Include the separator after the fourth field.
            const auto fullMove = query->fen.rfind(' ');
            const auto halfMove = query->fen.rfind(' ', fullMove - 1);
            target.positionKey = query->fen.substr(0, halfMove + 1);
        }
        return target;
    }

    [[nodiscard]] ListedGames listedGames() const
    {
        QStringList scope{displayedTitle};
        for (const auto& part : {displayedFilter.scopeLabel, displayedFilter.player, displayedFilter.event, displayedFilter.year})
            if (!part.isEmpty()) scope += part;
        return {visibleSources, displayedFilter.empty() ? nullptr : cachedSelection, scope.join(QStringLiteral(" · "))};
    }

    [[nodiscard]] bool displays(const QString& directory) const
    {
        return visibleSources && std::ranges::any_of(*visibleSources, [&](const auto& source) {
            return absoluteDatabasePath(QString::fromStdWString(source.path.wstring())).compare(directory, Qt::CaseInsensitive) == 0;
        });
    }
};

WorkspaceViewModel::WorkspaceViewModel(QObject* parent, const QString& sessions)
    : QObject(parent), session_(std::make_unique<SessionStore>(sessions)),
      gameTable_(std::make_unique<GameTableState>()), catalog_(std::make_unique<GameCatalogViewModel>()),
      preview_(std::make_unique<GamePreviewViewModel>()), boardGame_(std::make_unique<GamePreviewViewModel>()),
      openingTree_(std::make_unique<OpeningTreeViewModel>(*boardGame_)), ratings_(std::make_unique<RatingsViewModel>()),
      crosstable_(std::make_unique<CrosstableViewModel>())
{
    connect(this, &WorkspaceViewModel::importingChanged, this, [this](bool busy) {
        if (!busy) importTournamentGames();
    }, Qt::QueuedConnection);
    connect(session_.get(), &SessionStore::earlierFound, this, [this](const std::vector<EarlierSession>& found) {
        earlier_ = found;
        emit earlierSessionChanged();
    });
    // A copy at most this long after a change. The delay grows with the time that a copy takes.
    boardCopyDelay_.setSingleShot(true);
    boardCopyDelay_.setInterval(1000);
    connect(&boardCopyDelay_, &QTimer::timeout, this, &WorkspaceViewModel::copyBoard);
    const auto copyLater = [this] {
        if (!boardCopyDelay_.isActive() && (boardCopied_ || boardGame_->modified())) boardCopyDelay_.start();
    };
    connect(boardGame_.get(), &GamePreviewViewModel::editorChanged, this, copyLater);
    connect(boardGame_.get(), &GamePreviewViewModel::gameChanged, this, copyLater);
    connect(boardGame_.get(), &GamePreviewViewModel::restored, this, [this](bool ok, const QByteArray& state) {
        if (ok) return;
        unsavedGames_.push_back(state);
        storeUnsavedGames();
    });
    connect(boardGame_.get(), &GamePreviewViewModel::gameSaved, this, [this](const QString& path) {
        auto& table = *gameTable_;
        const auto directory = absoluteDatabasePath(path);
        if (!table.displays(directory)) return;
        openingTree_->refresh();
        table.editedDatabase = directory;
        if (!table.working) runGameTableRequest();
    });
    const auto browse = [this](chesscore::GameScope scope, QString label) {
        gameTable_->filter = {{}, {}, {}, std::move(scope), std::move(label)};
        emit gameTableRequested();
        requestGameTable(0);
    };
    connect(openingTree_.get(), &OpeningTreeViewModel::gamesRequested, this, [this, browse] {
        const auto query = openingTree_->query();
        openWindow(Window::Database);
        browse(query, tr("Position · %1").arg(QString::fromStdString(query.fen).section(' ', 0, 3)));
    });
    connect(catalog_.get(), &GameCatalogViewModel::playerRequested, this, [browse](const QString& player) {
        browse(player.toStdString(), tr("Player %1").arg(player));
    });
    connect(ratings_.get(), &RatingsViewModel::playerRequested, this, [browse](const QString& player) {
        browse(player.toStdString(), tr("Player %1").arg(player));
    });
    connect(crosstable_.get(), &CrosstableViewModel::gameRequested, this,
        [this](const chesscore::GameSource& source, quint64 game) { openGameOnBoard(source, game); });
    connect(catalog_.get(), &GameCatalogViewModel::tournamentRequested, this,
        [browse](const QString& event, const QString& site, quint32 edition) {
            QStringList label{tr("Tournament %1").arg(event), site, GameCatalogViewModel::formatDate(edition)};
            label.removeAll(QString{});
            browse(chesscore::TournamentKey{event.toStdString(), site.toStdString(), edition}, label.join(QStringLiteral(" · ")));
        });
}

WorkspaceViewModel::~WorkspaceViewModel() = default;

QList<GameTableColumn> WorkspaceViewModel::gameTableColumns()
{
    QList<GameTableColumn> columns;
    for (const auto& column : chesscore::game_columns()) {
        columns.push_back({QString::fromUtf8(column.tag.data(), static_cast<qsizetype>(column.tag.size())),
            QString::fromUtf8(column.title.data(), static_cast<qsizetype>(column.title.size())), column.visible});
    }
    return columns;
}

void WorkspaceViewModel::loadGameTablePage(quint64 first)
{
    requestGameTable(first);
}

void WorkspaceViewModel::showClipbase()
{
    openWindow(Window::Database);
    emit gameTableRequested();
    requestGameTable(clipbaseGames_ == 0 ? 0 : ((clipbaseGames_ - 1) / pageSize) * pageSize, {}, true);
}

void WorkspaceViewModel::openGameDatabase(const QString& directory)
{
    if (!deletingDatabase_.isEmpty() && absoluteDatabasePath(directory).compare(deletingDatabase_, Qt::CaseInsensitive) == 0) return;
    openWindow(Window::Database);
    requestGameTable(0, directory);
}

void WorkspaceViewModel::sortGameTable(int column, bool descending)
{
    auto& data = *gameTable_;
    data.column = column;
    data.descending = descending;
    requestGameTable(0);
}

void WorkspaceViewModel::filterGameTable(const QString& player, const QString& event, const QString& year)
{
    auto& filter = gameTable_->filter;
    filter.player = player.trimmed();
    filter.event = event.trimmed();
    filter.year = year.trimmed();
    requestGameTable(0);
}

void WorkspaceViewModel::clearGameTableFilters()
{
    gameTable_->filter = {};
    requestGameTable(0);
}

void WorkspaceViewModel::previewGame(int row)
{
    const auto target = gameTable_->gameAt(row);
    if (!target || (!deletingDatabase_.isEmpty() && absoluteDatabasePath(QString::fromStdWString(target->source.path.wstring()))
            .compare(deletingDatabase_, Qt::CaseInsensitive) == 0)) {
        preview_->clear();
        return;
    }
    preview_->load(target->source, target->game, target->positionKey);
}

void WorkspaceViewModel::openGameOnBoard(int row)
{
    if (const auto target = gameTable_->gameAt(row)) openGameOnBoard(target->source, target->game, target->positionKey);
}

void WorkspaceViewModel::openGameOnBoard(const chesscore::GameSource& source, quint64 game, const std::string& positionKey)
{
    if (!deletingDatabase_.isEmpty() && absoluteDatabasePath(QString::fromStdWString(source.path.wstring()))
            .compare(deletingDatabase_, Qt::CaseInsensitive) == 0) return;
    const bool same = boardGame_->isEditing(source, game);
    if (same || boardGame_->saving()) {
        if (same) boardGame_->goToMainLinePosition(positionKey);
        openWindow(Window::Board);
        return;
    }
    if (boardGame_->modified()) {
        gameTable_->boardTarget = BoardTarget{source, game, positionKey};
        openWindow(Window::Board);
        emit boardReplacementRequested();
        return;
    }
    boardGame_->loadEditor(source, game, positionKey);
    openWindow(Window::Board);
}

void WorkspaceViewModel::resolveBoardReplacement(bool discard)
{
    const auto target = std::exchange(gameTable_->boardTarget, {});
    if (discard && target && !boardGame_->saving()) boardGame_->loadEditor(target->source, target->game, target->positionKey);
}

void WorkspaceViewModel::saveBoardGame()
{
    if (compacting_) emit boardGame_->saveStatus(tr("Wait until the database is compacted, or cancel it. Your changes are kept."));
    else if (deletingDatabase_.isEmpty()) boardGame_->save();
}

void WorkspaceViewModel::deleteDatabase(const QString& directory)
{
    if (importing_ || directory.isEmpty() || gameTable_->working || boardGame_->saving()) return;
    const auto path = absoluteDatabasePath(directory);
    deletingDatabase_ = path;
    try {
        importWorker_ = std::jthread([this, path](std::stop_token stop) {
            bool ok = false;
            QString message;
            try {
                const QFileInfo info(path);
                if (!info.isDir() || info.isSymLink() || info.isJunction() || info.suffix().compare(QStringLiteral("ocdb"), Qt::CaseInsensitive) != 0) {
                    throw std::runtime_error("select a saved .ocdb database folder");
                }
                const auto source = chesscore::open_game_source(std::filesystem::path(path.toStdWString()));
                if (!source) throw std::runtime_error(source.error());
                if (stop.stop_requested()) throw std::runtime_error("database deletion cancelled");
                QFile trash(path);
                if (!trash.moveToTrash()) throw std::runtime_error(trash.errorString().toStdString());
                ok = true;
                message = tr("Moved %1 to the Recycle Bin.").arg(info.fileName());
            } catch (const std::exception& error) {
                message = tr("Could not delete the database. %1").arg(QString::fromUtf8(error.what()));
            }
            QMetaObject::invokeMethod(this, [this, path, ok, message] {
                deletingDatabase_.clear();
                importing_ = false;
                if (ok) emit databaseRemoved(path);
                emit importingChanged(false);
                emit clipbaseOutputFinished(ok, message);
            }, Qt::QueuedConnection);
        });
        importing_ = true;
        const auto& saved = gameTable_->saved;
        if (saved && absoluteDatabasePath(QString::fromStdWString(saved->path.wstring())).compare(path, Qt::CaseInsensitive) == 0) {
            openingTree_->cancel();
            catalog_->cancel();
            preview_->clear();
            showClipbase();
        }
        emit jobStarted(tr("Deleting database…"));
        emit importingChanged(true);
    } catch (const std::exception& error) {
        deletingDatabase_.clear();
        emit clipbaseOutputFinished(false, QString::fromUtf8(error.what()));
    }
}

void WorkspaceViewModel::startDatabaseJob(const QString& started, const QString& failed, const QString& cancelled, DatabaseJob job)
{
    try {
        importWorker_ = std::jthread([this, failed, cancelled, job = std::move(job)](std::stop_token stop) {
            std::function<QString()> complete;
            QString message;
            try {
                QElapsedTimer timer;
                timer.start();
                qint64 lastUpdate = -100;
                complete = job(stop, [&](std::uint64_t done, std::uint64_t total) {
                    if (timer.elapsed() - lastUpdate < 100) return;
                    lastUpdate = timer.elapsed();
                    QMetaObject::invokeMethod(this, [this, done, total] { emit jobProgress(done, total); }, Qt::QueuedConnection);
                });
            } catch (const std::exception& error) {
                message = stop.stop_requested() ? cancelled : failed + u' ' + sentence(QString::fromUtf8(error.what()));
            }
            QMetaObject::invokeMethod(this, [this, complete = std::move(complete), message] {
                importing_ = compacting_ = false;
                const auto text = complete ? complete() : message;
                emit importingChanged(false);
                emit clipbaseOutputFinished(static_cast<bool>(complete), text);
            }, Qt::QueuedConnection);
        });
        importing_ = true;
        emit jobStarted(started);
        emit importingChanged(true);
    } catch (const std::exception& error) {
        compacting_ = false;
        emit clipbaseOutputFinished(false, QString::fromUtf8(error.what()));
    }
}

void WorkspaceViewModel::checkDatabase(const QString& directory)
{
    if (importing_ || directory.isEmpty()) return;
    const auto path = absoluteDatabasePath(directory);
    const auto name = QFileInfo(path).fileName();
    startDatabaseJob(tr("Checking %1…").arg(name), tr("Could not check %1.").arg(name), tr("The check was cancelled."),
        [this, path, name](std::stop_token stop, const auto& progress) -> std::function<QString()> {
            const auto check = chesscore::check_database(std::filesystem::path(path.toStdWString()), stop, progress);
            if (!check) throw std::runtime_error(check.error());
            return [this, path, name, check = *check] {
                const QLocale locale;
                if (check.index_removed && gameTable_->displays(path)) openingTree_->refresh();
                QStringList text;
                if (check.problem_count == 0) {
                    text << tr("No problems found in %1 games.").arg(locale.toString(check.games));
                    if (check.recorded) text << tr("The database had no checksums. They have been added for the next check.");
                } else {
                    text << tr("%1 problems found in %2 games.").arg(locale.toString(check.problem_count), locale.toString(check.games));
                    if (check.damaged_games != 0)
                        text << tr("%1 games cannot be read. Copy Readable Games saves the others to a new database.").arg(locale.toString(check.damaged_games));
                    if (check.problem_count > chesscore::maximum_problems)
                        text << tr("The first %1 are listed.").arg(locale.toString(static_cast<quint64>(chesscore::maximum_problems)));
                }
                if (check.index_removed) text << tr("The position index was wrong and has been removed. The Opening Tree builds it again.");
                if (check.edited != 0) text << tr("%1 edited games are stored separately. Compact Database merges them.").arg(locale.toString(check.edited));
                emit databaseReported({path, text.join(u' '), problemList(check.problems)});
                return check.problem_count == 0 ? tr("No problems found in %1.").arg(name)
                    : tr("%1 problems found in %2.").arg(locale.toString(check.problem_count), name);
            };
        });
}

void WorkspaceViewModel::compactDatabase(const QString& directory)
{
    if (importing_ || directory.isEmpty() || gameTable_->working || boardGame_->saving()) return;
    const auto path = absoluteDatabasePath(directory);
    const auto name = QFileInfo(path).fileName();
    const bool displayed = gameTable_->displays(path);
    if (displayed) openingTree_->cancel(); // Windows does not replace a folder while its files are read.
    compacting_ = true;
    startDatabaseJob(tr("Compacting %1…").arg(name), tr("Could not compact %1.").arg(name), tr("Compaction was cancelled. The database is unchanged."),
        [this, path, name, displayed](std::stop_token stop, const auto& progress) -> std::function<QString()> {
            const auto result = chesscore::compact_database(std::filesystem::path(path.toStdWString()), stop, progress);
            if (!result) throw std::runtime_error(result.error());
            return [this, path, name, displayed, result = *result] {
                if (displayed) openingTree_->refresh();
                if (result.merged == 0) return tr("%1 is already compact.").arg(name);
                emit databaseReady(path, result.games);
                const QLocale locale;
                return tr("Merged %1 edited games in %2. Size: %3, was %4.").arg(locale.toString(result.merged), name,
                    locale.formattedDataSize(static_cast<qint64>(result.bytes_after), 1), locale.formattedDataSize(static_cast<qint64>(result.bytes_before), 1));
            };
        });
}

void WorkspaceViewModel::copyReadableGames(const QString& directory, const QString& destination)
{
    if (importing_ || directory.isEmpty() || destination.isEmpty()) return;
    const auto path = absoluteDatabasePath(directory);
    const auto name = QFileInfo(path).fileName();
    startDatabaseJob(tr("Copying the readable games of %1…").arg(name), tr("Could not copy the games of %1.").arg(name), tr("Copying was cancelled. No database was created."),
        [this, path, destination](std::stop_token stop, const auto& progress) -> std::function<QString()> {
            const auto result = chesscore::salvage_database(std::filesystem::path(path.toStdWString()),
                std::filesystem::path(destination.toStdWString()), stop, progress);
            if (!result) throw std::runtime_error(result.error());
            return [this, path, destination, result = *result] {
                const QLocale locale;
                auto text = tr("Copied %1 games to %2.").arg(locale.toString(result.games), QFileInfo(destination).fileName());
                if (result.skipped != 0) text += u' ' + tr("%1 games could not be read.").arg(locale.toString(result.skipped));
                if (result.restored != 0) text += u' ' + tr("%1 games were copied without their last edit, which could not be read.").arg(locale.toString(result.restored));
                emit databaseReady(destination, result.games);
                emit databaseReported({path, text, problemList(result.problems)});
                return text;
            };
        });
}

bool WorkspaceViewModel::canProcessPlayerNames() const
{
    return !importing_ && !gameTable_->working && gameTable_->visibleSources && !gameTable_->visibleSources->empty();
}

void WorkspaceViewModel::writePlayerNameTemplate(const QString& destination)
{
    runPlayerNameJob({}, destination);
}

void WorkspaceViewModel::normalizePlayerNames(const QString& destination)
{
    const QDir appDirectory(QCoreApplication::applicationDirPath());
    runPlayerNameJob(appDirectory.filePath(QStringLiteral("player-names.bin")), destination);
}

void WorkspaceViewModel::normalizePlayerNames(const QString& names, const QString& destination)
{
    if (!names.isEmpty()) runPlayerNameJob(names, destination);
}

void WorkspaceViewModel::runPlayerNameJob(const QString& names, const QString& destination)
{
    if (!canProcessPlayerNames() || destination.isEmpty()) return;
    try {
        importWorker_ = std::jthread([this, sources = gameTable_->visibleSources, names, destination](std::stop_token stop) {
            bool ok = false;
            QString message;
            std::optional<quint64> games;
            try {
                const std::filesystem::path target(destination.toStdWString());
                if (names.isEmpty()) {
                    const auto exported = chesscore::export_player_names(*sources, target, stop);
                    if (!exported) throw std::runtime_error(exported.error());
                    message = tr("Exported %1 player aliases.").arg(*exported);
                } else {
                    const auto normalized = chesscore::normalize_player_names(*sources, std::filesystem::path(names.toStdWString()), target, stop);
                    if (!normalized) throw std::runtime_error(normalized.error());
                    games = normalized->games;
                    message = tr("Updated %1 player-name tags in a new database of %2 games.").arg(normalized->replacements).arg(*games);
                }
                ok = true;
            } catch (const std::exception& error) {
                message = stop.stop_requested() ? tr("Player-name job cancelled.") : QString::fromUtf8(error.what());
            }
            QMetaObject::invokeMethod(this, [this, ok, games, destination, message] {
                importing_ = false;
                if (games) databaseReady(destination, *games);
                emit importingChanged(false);
                emit clipbaseOutputFinished(ok, message);
                if (games) openGameDatabase(destination);
            }, Qt::QueuedConnection);
        });
        importing_ = true;
        emit jobStarted(names.isEmpty() ? tr("Exporting player-name template…") : tr("Normalizing player names…"));
        emit importingChanged(true);
    } catch (const std::exception& error) {
        emit clipbaseOutputFinished(false, QString::fromUtf8(error.what()));
    }
}

void WorkspaceViewModel::cancelGameTableWork()
{
    auto& data = *gameTable_;
    if (data.pending) {
        data.pending.reset();
        data.column = data.displayedColumn;
        data.descending = data.displayedDescending;
        data.filter = data.displayedFilter;
        data.clipbaseRequested = !data.saved;
        emit gameTableFilter(data.filter.player, data.filter.event, data.filter.year, data.filter.scopeLabel);
    }
    pageWorker_.request_stop();
}

void WorkspaceViewModel::requestGameTable(quint64 first, const QString& open, bool switchToClipbase)
{
    auto& data = *gameTable_;
    Request request;
    request.ticket = ++data.ticket;
    request.first = first;
    request.open = open;
    request.switchToClipbase = switchToClipbase;
    data.clipbaseRequested = open.isEmpty() && (switchToClipbase || !data.saved);
    if (open.isEmpty()) {
        if (!switchToClipbase) {
            request.column = data.column;
            request.descending = data.descending;
            request.filter = data.filter;
            if (const auto* query = std::get_if<chesscore::PositionQuery>(&request.filter.scope);
                query && (data.saved || (data.visibleSources && data.visibleSources->size() == batches_.size())) &&
                *query == openingTree_->query() && openingTree_->ready()) {
                const auto tree = openingTree_->result();
                request.positionMatches = std::shared_ptr<const chesscore::GameSelection>(tree, &tree->matches);
            } else if (request.filter.scope == data.displayedFilter.scope) {
                request.positionMatches = data.positionMatches;
            }
            if (request.positionMatches && request.filter.player.isEmpty() && request.filter.event.isEmpty() &&
                request.filter.year.isEmpty()) request.selection = request.positionMatches;
            if (data.cachedSelection && data.displayedFilter == data.filter) {
                request.selection = data.cachedSelection;
                if (data.displayedColumn == data.column) request.order = data.cachedOrder;
            }
        }
        if (!data.clipbaseRequested) {
            request.title = data.savedTitle;
            request.sources.push_back(*data.saved);
        } else {
            request.title = tr("Clipbase");
            for (const auto& batch : batches_) request.sources.push_back({batch.path, batch.games});
        }
    } else {
        request.title = QFileInfo(open).fileName();
    }
    data.pending = std::move(request);
    if (data.working) {
        pageWorker_.request_stop();
    } else {
        runGameTableRequest();
    }
}

void WorkspaceViewModel::runGameTableRequest()
{
    auto& state = *gameTable_;
    if (!state.pending) {
        state.working = false;
        if (std::exchange(state.tournamentClipbaseRefresh, false) && !state.saved && state.visibleSources) {
            state.cachedOrder.reset();
            state.cachedSelection.reset();
            state.positionMatches.reset();
            requestGameTable(state.first);
            return;
        }
        const auto edited = std::exchange(state.editedDatabase, {});
        if (!edited.isEmpty() && state.displays(edited)) {
            state.cachedOrder.reset();
            state.cachedSelection.reset();
            state.positionMatches.reset();
            requestGameTable(state.first);
            return;
        }
        emit gameTableBusy(false, Work::Loading);
        return;
    }
    auto request = std::move(*state.pending);
    state.pending.reset();
    const auto work = !request.filter.empty() && !request.selection ? Work::Filtering
        : request.column >= 0 && !request.order ? Work::Sorting : Work::Loading;
    const auto first = request.first;
    try {
        pageWorker_ = std::jthread([this, request = std::move(request)](std::stop_token stop) mutable {
            Result result;
            try {
                if (!request.open.isEmpty()) {
                    auto opened = chesscore::open_game_source(std::filesystem::path(request.open.toStdWString()));
                    if (!opened) throw std::runtime_error(opened.error());
                    result.opened = *opened;
                    request.sources.push_back(std::move(*opened));
                }
                for (const auto& source : request.sources) result.sourceGames += source.games;
                QElapsedTimer timer;
                timer.start();
                qint64 lastUpdate = -100;
                const auto progress = [&](Work phase, std::uint64_t scanned, std::uint64_t total) {
                    if (timer.elapsed() - lastUpdate < 100 && scanned != total) return;
                    lastUpdate = timer.elapsed();
                    QMetaObject::invokeMethod(this, [this, ticket = request.ticket, scanned, total, phase, stop] {
                        if (gameTable_->ticket == ticket && !stop.stop_requested()) emit gameTableScan(scanned, total, phase);
                    }, Qt::QueuedConnection);
                };
                result.selection = request.selection;
                if (!request.filter.empty() && !result.selection) {
                    const chesscore::GameFilter filter{request.filter.player.toStdString(), request.filter.event.toStdString(),
                        request.filter.year.toStdString(), request.filter.scope};
                    auto selection = chesscore::filter_games(request.sources, filter, stop,
                        [&](std::uint64_t scanned, std::uint64_t total) { progress(Work::Filtering, scanned, total); },
                        request.positionMatches.get());
                    if (!selection) throw std::runtime_error(selection.error());
                    result.selection = std::make_shared<chesscore::GameSelection>(std::move(*selection));
                }
                result.games = result.selection ? result.selection->size() : result.sourceGames;
                result.order = request.order;
                if (request.column >= 0 && !result.order) {
                    auto order = chesscore::sort_games(request.sources, static_cast<std::size_t>(request.column), stop,
                        [&](std::uint64_t scanned, std::uint64_t total) { progress(Work::Sorting, scanned, total); },
                        result.selection.get());
                    if (!order) throw std::runtime_error(order.error());
                    result.order = std::make_shared<chesscore::GameOrder>(std::move(*order));
                }
                if (request.first >= result.games) {
                    request.first = result.games == 0 ? 0 : ((result.games - 1) / pageSize) * pageSize;
                }
                const auto page = chesscore::game_table_page(request.sources, request.first, static_cast<std::uint32_t>(pageSize),
                    result.order.get(), request.descending, stop, result.selection.get(), &result.references);
                if (!page) throw std::runtime_error(page.error());
                for (const auto& row : *page) {
                    QStringList cells;
                    cells.reserve(static_cast<qsizetype>(row.size()));
                    for (const auto& cell : row) cells.push_back(QString::fromUtf8(cell));
                    result.rows.push_back(std::move(cells));
                }
            } catch (const std::exception& error) {
                result.error = stop.stop_requested() ? tr("Operation cancelled.") : QString::fromUtf8(error.what());
                result.damaged = !request.open.isEmpty() && QFileInfo::exists(request.open + QStringLiteral("/games.idx"));
            }
            QMetaObject::invokeMethod(this, [this, request = std::move(request), result = std::move(result), stop]() mutable {
                auto& data = *gameTable_;
                if (request.ticket == data.ticket) {
                    if (stop.stop_requested()) result.error = tr("Operation cancelled.");
                    if (result.error.isEmpty()) {
                        const bool sourceChanged = result.opened.has_value() || request.switchToClipbase;
                        if (sourceChanged) {
                            data.saved = std::move(result.opened);
                            data.savedTitle = data.saved ? request.title : QString{};
                            ratings_->clear();
                        }
                        data.cachedOrder = std::move(result.order);
                        data.cachedSelection = std::move(result.selection);
                        data.positionMatches = std::move(request.positionMatches);
                        const bool filterChanged = data.displayedFilter != request.filter || request.switchToClipbase || !request.open.isEmpty();
                        data.filter = data.displayedFilter = request.filter;
                        data.column = data.displayedColumn = request.column;
                        data.descending = data.displayedDescending = request.descending;
                        if (sourceChanged || !data.visibleSources || *data.visibleSources != request.sources) {
                            data.visibleSources = std::make_shared<const std::vector<chesscore::GameSource>>(std::move(request.sources));
                            catalog_->setSources(data.visibleSources, sourceChanged);
                            openingTree_->setSources(data.visibleSources, request.title);
                        }
                        data.visibleGames = std::move(result.references);
                        data.first = request.first;
                        data.displayedTitle = request.title;
                        crosstable_->setGames(data.listedGames());
                        preview_->clear();
                        if (filterChanged) emit gameTableFilter(data.filter.player, data.filter.event, data.filter.year, data.filter.scopeLabel);
                        emit gameTableSource(request.title, result.games, result.sourceGames);
                        if (!request.open.isEmpty()) emit databaseReady(request.open, result.sourceGames);
                    } else {
                        result.rows.clear();
                        // In the list it can be checked.
                        if (result.damaged && !stop.stop_requested()) emit databaseReady(request.open, result.opened ? result.opened->games : 0);
                        if (!stop.stop_requested() && (result.damaged || (request.open.isEmpty() && data.saved)))
                            result.error = tr("%1 Check Database in the Databases window finds damaged games.").arg(sentence(result.error));
                        data.column = data.displayedColumn;
                        data.descending = data.displayedDescending;
                        data.clipbaseRequested = !data.saved;
                        if (data.filter != data.displayedFilter) {
                            data.filter = data.displayedFilter;
                            emit gameTableFilter(data.filter.player, data.filter.event, data.filter.year, data.filter.scopeLabel);
                        }
                    }
                    emit gameTableOrder(data.displayedColumn, data.displayedDescending);
                    emit gameTablePageReady(request.first, result.rows, result.error);
                }
                runGameTableRequest();
            }, Qt::QueuedConnection);
        });
        state.working = true;
        emit gameTableBusy(true, work);
    } catch (const std::exception& error) {
        state.working = false;
        state.column = state.displayedColumn;
        state.descending = state.displayedDescending;
        state.filter = state.displayedFilter;
        state.clipbaseRequested = !state.saved;
        emit gameTableFilter(state.filter.player, state.filter.event, state.filter.year, state.filter.scopeLabel);
        emit gameTableBusy(false, Work::Loading);
        emit gameTablePageReady(first, {}, QString::fromUtf8(error.what()));
    }
}

void WorkspaceViewModel::calculateRatings(const RatingOptions& options)
{
    const auto& data = *gameTable_;
    if (data.working || !data.visibleSources) return;
    ratings_->calculate(data.listedGames(), options);
}

void WorkspaceViewModel::refreshTournamentClipbase()
{
    auto& table = *gameTable_;
    table.tournamentClipbaseRefresh = true;
    if (!table.working) runGameTableRequest();
}

}
