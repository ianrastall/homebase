#include <ocdb/workspace_view_model.hpp>

#include <chesscore/game_table.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>

#include <optional>
#include <stdexcept>

namespace ocdb {
namespace {

struct Request {
    quint64 ticket = 0;
    quint64 first = 0;
    int column = -1;
    bool descending = false;
    QString title;
    QString open;
    std::vector<chesscore::GameSource> sources;
    std::shared_ptr<const chesscore::GameOrder> order;
};

struct Result {
    quint64 games = 0;
    QList<QStringList> rows;
    QString error;
    std::optional<chesscore::GameSource> opened;
    std::shared_ptr<const chesscore::GameOrder> order;
};

}

struct WorkspaceViewModel::GameTableState {
    std::optional<chesscore::GameSource> saved;
    QString savedTitle;
    std::optional<Request> pending;
    std::shared_ptr<const chesscore::GameOrder> cachedOrder;
    int cachedColumn = -1;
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
    auto& data = *gameTable_;
    data.saved.reset();
    data.savedTitle.clear();
    data.column = data.displayedColumn = data.cachedColumn = -1;
    data.cachedOrder.reset();
    openWindow(Window::Database);
    requestGameTable(clipbaseGames_ == 0 ? 0 : ((clipbaseGames_ - 1) / pageSize) * pageSize);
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

void WorkspaceViewModel::cancelGameTableWork()
{
    gameTable_->pending.reset();
    pageWorker_.request_stop();
}

void WorkspaceViewModel::requestGameTable(quint64 first, const QString& open)
{
    auto& data = *gameTable_;
    Request request;
    request.ticket = ++data.ticket;
    request.first = first;
    request.open = open;
    if (open.isEmpty()) {
        request.column = data.column;
        request.descending = data.descending;
        if (data.cachedColumn == data.column) request.order = data.cachedOrder;
        if (data.saved) {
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
        emit gameTableBusy(false, false);
        return;
    }
    auto request = std::move(*state.pending);
    state.pending.reset();
    const bool sorting = request.column >= 0 && !request.order;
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
                for (const auto& source : request.sources) result.games += source.games;
                result.order = request.order;
                if (request.column >= 0 && !result.order) {
                    QElapsedTimer timer;
                    timer.start();
                    qint64 lastUpdate = -100;
                    auto order = chesscore::sort_games(request.sources, static_cast<std::size_t>(request.column), stop,
                        [&](std::uint64_t scanned, std::uint64_t total) {
                            if (timer.elapsed() - lastUpdate < 100 && scanned != total) return;
                            lastUpdate = timer.elapsed();
                            QMetaObject::invokeMethod(this, [this, ticket = request.ticket, scanned, total] {
                                if (gameTable_->ticket == ticket) emit gameTableScan(scanned, total);
                            }, Qt::QueuedConnection);
                        });
                    if (!order) throw std::runtime_error(order.error());
                    result.order = std::make_shared<chesscore::GameOrder>(std::move(*order));
                }
                const auto page = chesscore::game_table_page(request.sources, request.first, static_cast<std::uint32_t>(pageSize),
                    result.order.get(), request.descending, stop);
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
            QMetaObject::invokeMethod(this, [this, request = std::move(request), result = std::move(result)] {
                auto& data = *gameTable_;
                if (request.ticket == data.ticket) {
                    if (result.error.isEmpty()) {
                        if (result.opened) {
                            data.saved = result.opened;
                            data.savedTitle = request.title;
                            data.column = -1;
                        }
                        data.cachedOrder = result.order;
                        data.cachedColumn = request.column;
                        data.displayedColumn = request.column;
                        data.displayedDescending = request.descending;
                        emit gameTableSource(request.title, result.games);
                    } else {
                        data.column = data.displayedColumn;
                        data.descending = data.displayedDescending;
                    }
                    emit gameTableOrder(data.displayedColumn, data.displayedDescending);
                    emit gameTablePageReady(request.first, result.rows, result.error);
                }
                runGameTableRequest();
            }, Qt::QueuedConnection);
        });
        state.working = true;
        emit gameTableBusy(true, sorting);
    } catch (const std::exception& error) {
        state.working = false;
        emit gameTableBusy(false, false);
        emit gameTablePageReady(first, {}, QString::fromUtf8(error.what()));
    }
}

}
