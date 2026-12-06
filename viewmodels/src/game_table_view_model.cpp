#include <ocdb/workspace_view_model.hpp>

#include <chesscore/game_table.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>

#include <optional>
#include <stdexcept>

namespace ocdb {
namespace {

using Work = WorkspaceViewModel::GameTableWork;

struct Filter {
    QString player;
    QString event;
    QString year;

    bool operator==(const Filter&) const = default;
    bool empty() const { return player.isEmpty() && event.isEmpty() && year.isEmpty(); }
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
    std::shared_ptr<const chesscore::GameSelection> selection;
    std::shared_ptr<const chesscore::GameOrder> order;
};

struct Result {
    quint64 games = 0;
    quint64 sourceGames = 0;
    QList<QStringList> rows;
    QString error;
    std::optional<chesscore::GameSource> opened;
    std::shared_ptr<const chesscore::GameSelection> selection;
    std::shared_ptr<const chesscore::GameOrder> order;
};

}

struct WorkspaceViewModel::GameTableState {
    std::optional<chesscore::GameSource> saved;
    QString savedTitle;
    std::optional<Request> pending;
    std::shared_ptr<const chesscore::GameOrder> cachedOrder;
    std::shared_ptr<const chesscore::GameSelection> cachedSelection;
    Filter filter;
    Filter displayedFilter;
    bool clipbaseRequested = true;
    int column = -1;
    bool descending = false;
    int displayedColumn = -1;
    bool displayedDescending = false;
    bool working = false;
    quint64 ticket = 0;
};

WorkspaceViewModel::WorkspaceViewModel(QObject* parent)
    : QObject(parent), clipbase_(QDir::temp().filePath(QStringLiteral("Homebase-Clipbase-XXXXXX"))),
      gameTable_(std::make_unique<GameTableState>())
{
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
    requestGameTable(clipbaseGames_ == 0 ? 0 : ((clipbaseGames_ - 1) / pageSize) * pageSize, {}, true);
}

void WorkspaceViewModel::refreshClipbaseAfterImport()
{
    auto& data = *gameTable_;
    if (!data.clipbaseRequested) return;
    if (data.saved) {
        showClipbase();
        return;
    }
    openWindow(Window::Database);
    data.cachedOrder.reset();
    data.cachedSelection.reset();
    const auto first = data.filter.empty() && data.column < 0 ? ((clipbaseGames_ - 1) / pageSize) * pageSize : 0;
    requestGameTable(first);
}

void WorkspaceViewModel::openGameDatabase(const QString& directory)
{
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
    gameTable_->filter = {player.trimmed(), event.trimmed(), year.trimmed()};
    requestGameTable(0);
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
        emit gameTableFilter(data.filter.player, data.filter.event, data.filter.year);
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
            if (data.displayedFilter == data.filter) {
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
                        request.filter.year.toStdString()};
                    auto selection = chesscore::filter_games(request.sources, filter, stop,
                        [&](std::uint64_t scanned, std::uint64_t total) { progress(Work::Filtering, scanned, total); });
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
                    result.order.get(), request.descending, stop, result.selection.get());
                if (!page) throw std::runtime_error(page.error());
                for (const auto& row : *page) {
                    QStringList cells;
                    cells.reserve(static_cast<qsizetype>(row.size()));
                    for (const auto& cell : row) cells.push_back(QString::fromUtf8(cell));
                    result.rows.push_back(std::move(cells));
                }
            } catch (const std::exception& error) {
                result.error = stop.stop_requested() ? tr("Operation cancelled.") : QString::fromUtf8(error.what());
            }
            QMetaObject::invokeMethod(this, [this, request = std::move(request), result = std::move(result), stop]() mutable {
                auto& data = *gameTable_;
                if (request.ticket == data.ticket) {
                    if (stop.stop_requested()) result.error = tr("Operation cancelled.");
                    if (result.error.isEmpty()) {
                        if (result.opened || request.switchToClipbase) {
                            data.saved = std::move(result.opened);
                            data.savedTitle = data.saved ? request.title : QString{};
                        }
                        data.cachedOrder = std::move(result.order);
                        data.cachedSelection = std::move(result.selection);
                        const bool filterChanged = data.displayedFilter != request.filter || request.switchToClipbase || !request.open.isEmpty();
                        data.filter = data.displayedFilter = request.filter;
                        data.column = data.displayedColumn = request.column;
                        data.descending = data.displayedDescending = request.descending;
                        if (filterChanged) emit gameTableFilter(data.filter.player, data.filter.event, data.filter.year);
                        emit gameTableSource(request.title, result.games, result.sourceGames);
                    } else {
                        result.rows.clear();
                        data.column = data.displayedColumn;
                        data.descending = data.displayedDescending;
                        data.clipbaseRequested = !data.saved;
                        if (data.filter != data.displayedFilter) {
                            data.filter = data.displayedFilter;
                            emit gameTableFilter(data.filter.player, data.filter.event, data.filter.year);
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
        emit gameTableFilter(state.filter.player, state.filter.event, state.filter.year);
        emit gameTableBusy(false, Work::Loading);
        emit gameTablePageReady(first, {}, QString::fromUtf8(error.what()));
    }
}

}
