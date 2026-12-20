#include <ocdb/game_catalog_view_model.hpp>

#include <chesscore/game_catalog.hpp>

#include "latest_task.hpp"

#include <QAbstractTableModel>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QLocale>
#include <QThreadPool>

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

namespace ocdb {
namespace {

using Section = GameCatalogViewModel::Section;
using Rows = std::shared_ptr<const std::vector<std::size_t>>;

constexpr std::size_t index(Section section) { return static_cast<std::size_t>(section); }

Rows matchingRows(const chesscore::GameCatalog& catalog, Section section, const QString& query, std::stop_token stop)
{
    if (query.isEmpty()) return {};
    const auto which = section == Section::Players ? chesscore::CatalogSection::players : chesscore::CatalogSection::tournaments;
    return std::make_shared<const std::vector<std::size_t>>(chesscore::find_catalog_rows(catalog, which, query.toStdString(), stop));
}

QString scoreText(const chesscore::ColorScore& score)
{
    const auto completed = score.wins + score.draws + score.losses;
    if (!completed) return {};
    const QLocale locale;
    return QStringLiteral("%1 / %2").arg(locale.toString(score.wins + score.draws * 0.5, 'f', score.draws % 2),
        locale.toString(completed));
}

class CatalogModel final : public QAbstractTableModel {
public:
    CatalogModel(Section section, QStringList titles) : section_(section), titles_(std::move(titles)) {}

    void replace(std::shared_ptr<const chesscore::GameCatalog> catalog, Rows rows)
    {
        beginResetModel();
        catalog_ = std::move(catalog);
        rows_ = std::move(rows);
        endResetModel();
    }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        if (parent.isValid() || !catalog_) return 0;
        const auto count = rows_ ? rows_->size() : section_ == Section::Players ? catalog_->players.size() : catalog_->tournaments.size();
        return static_cast<int>(std::min(count, static_cast<std::size_t>(std::numeric_limits<int>::max())));
    }

    int columnCount(const QModelIndex& parent) const override { return parent.isValid() ? 0 : static_cast<int>(titles_.size()); }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation == Qt::Horizontal && role == Qt::DisplayRole && section >= 0 && section < titles_.size()) {
            return titles_.at(section);
        }
        return QAbstractTableModel::headerData(section, orientation, role);
    }

    QVariant data(const QModelIndex& cell, int role) const override
    {
        if (!cell.isValid() || cell.row() >= rowCount()) return {};
        const auto row = ordinal(cell.row());
        const int column = cell.column();
        if (role == Qt::TextAlignmentRole && (section_ == Section::Players ? column > 0 && column < 6 : column == 3 || column == 4)) {
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        }
        if (section_ == Section::Players) return playerData(catalog_->players[row], column, role);
        if (role != Qt::DisplayRole) return {};
        const auto& event = catalog_->tournaments[row];
        const QLocale locale;
        using Vm = GameCatalogViewModel;
        switch (column) {
        case 0: return QString::fromUtf8(event.key.event);
        case 1: return QString::fromUtf8(event.key.site);
        case 2: return Vm::formatDate(event.key.edition);
        case 3: return locale.toString(event.games);
        case 4: return event.rounds ? locale.toString(static_cast<quint64>(event.rounds)) : QString{};
        case 5: return Vm::formatDate(event.dates.first);
        case 6: return Vm::formatDate(event.dates.last);
        default: return {};
        }
    }

    [[nodiscard]] std::size_t ordinal(int row) const
    {
        const auto index = static_cast<std::size_t>(row);
        return rows_ ? rows_->at(index) : index;
    }

private:
    static QVariant playerData(const chesscore::PlayerSummary& player, int column, int role)
    {
        if (role == Qt::ToolTipRole && (column == 2 || column == 3)) {
            const auto& score = column == 2 ? player.white : player.black;
            return QCoreApplication::translate("GameCatalogViewModel", "%1 wins, %2 draws, %3 losses, %4 unfinished")
                .arg(score.wins).arg(score.draws).arg(score.losses).arg(score.unfinished);
        }
        if (role != Qt::DisplayRole) return {};
        using Vm = GameCatalogViewModel;
        switch (column) {
        case 0: return QString::fromUtf8(player.name);
        case 1: return QLocale().toString(player.games);
        case 2: return scoreText(player.white);
        case 3: return scoreText(player.black);
        case 4: return player.minimum_elo ? QString::number(player.minimum_elo) : QString{};
        case 5: return player.maximum_elo ? QString::number(player.maximum_elo) : QString{};
        case 6: return Vm::formatDate(player.dates.first);
        case 7: return Vm::formatDate(player.dates.last);
        default: return {};
        }
    }

    Section section_;
    QStringList titles_;
    std::shared_ptr<const chesscore::GameCatalog> catalog_;
    Rows rows_;
};

}

struct GameCatalogViewModel::State {
    explicit State(GameCatalogViewModel& owner) : task(owner) {}

    CatalogModel players{Section::Players, {tr("Player"), tr("Games"), tr("White score"), tr("Black score"),
        tr("Lowest Elo"), tr("Highest Elo"), tr("First game"), tr("Last game")}};
    CatalogModel tournaments{Section::Tournaments, {tr("Event"), tr("Site"), tr("Edition"), tr("Games"), tr("Rounds"),
        tr("First game"), tr("Last game")}};
    std::shared_ptr<const std::vector<chesscore::GameSource>> sources;
    std::shared_ptr<const chesscore::GameCatalog> catalog;
    std::array<QString, 2> queries;
    QString status;
    bool active = false;
    bool busy = false;
    LatestTask task;

    CatalogModel& model(Section section) { return section == Section::Players ? players : tournaments; }
};

GameCatalogViewModel::GameCatalogViewModel(QObject* parent) : QObject(parent), state_(std::make_unique<State>(*this)) {}
GameCatalogViewModel::~GameCatalogViewModel() = default;

QAbstractItemModel* GameCatalogViewModel::model(Section section) const { return &state_->model(section); }
bool GameCatalogViewModel::hasSources() const { return state_->sources && !state_->sources->empty(); }
bool GameCatalogViewModel::ready() const { return state_->catalog != nullptr; }
bool GameCatalogViewModel::busy() const { return state_->busy; }
const QString& GameCatalogViewModel::status() const { return state_->status; }
const QString& GameCatalogViewModel::query(Section section) const { return state_->queries[index(section)]; }

QString GameCatalogViewModel::formatDate(quint32 date)
{
    if (date == 0) return {};
    auto text = QStringLiteral("%1").arg(date / 10000, 4, 10, u'0');
    const auto month = date / 100 % 100;
    const auto day = date % 100;
    if (month) text += QStringLiteral(".%1").arg(month, 2, 10, u'0');
    if (day) text += QStringLiteral(".%1").arg(day, 2, 10, u'0');
    return text;
}

void GameCatalogViewModel::setSources(std::shared_ptr<const std::vector<chesscore::GameSource>> sources, bool resetSearch)
{
    state_->task.cancel();
    state_->sources = std::move(sources);
    state_->catalog.reset();
    state_->players.replace({}, {});
    state_->tournaments.replace({}, {});
    if (resetSearch) state_->queries = {};
    state_->busy = false;
    state_->status.clear();
    emit searchesChanged();
    if (state_->active && hasSources()) load();
    else emit stateChanged();
}

void GameCatalogViewModel::setActive(bool active)
{
    state_->active = active;
    if (active && !ready() && !busy()) load();
}

void GameCatalogViewModel::load()
{
    if (!hasSources() || ready() || busy()) return;
    state_->busy = true;
    state_->status = tr("Reading game headers…");
    emit stateChanged();
    state_->task.submit([this, sources = state_->sources, queries = state_->queries](std::stop_token stop) -> LatestTask::Completion {
        QElapsedTimer timer;
        timer.start();
        qint64 lastUpdate = -100;
        auto built = chesscore::build_game_catalog(*sources, stop, [&](std::uint64_t scanned, std::uint64_t total) {
            if (timer.elapsed() - lastUpdate < 100 && scanned != total) return;
            lastUpdate = timer.elapsed();
            QMetaObject::invokeMethod(this, [this, scanned, total, stop] {
                if (!stop.stop_requested()) emit scanProgress(scanned, total);
            }, Qt::QueuedConnection);
        });
        if (!built) throw std::runtime_error(built.error());
        // A source switch can retire hundreds of thousands of names at once.
        auto catalog = std::shared_ptr<const chesscore::GameCatalog>(new chesscore::GameCatalog(std::move(*built)),
            [](const chesscore::GameCatalog* old) { QThreadPool::globalInstance()->start([old] { delete old; }); });
        auto players = matchingRows(*catalog, Section::Players, queries[0], stop);
        auto tournaments = matchingRows(*catalog, Section::Tournaments, queries[1], stop);
        return [this, catalog = std::move(catalog), players = std::move(players), tournaments = std::move(tournaments)] {
            state_->catalog = catalog;
            state_->players.replace(catalog, players);
            state_->tournaments.replace(catalog, tournaments);
            state_->busy = false;
            state_->status.clear();
            emit stateChanged();
        };
    }, [this](QString error) {
        state_->busy = false;
        state_->status = tr("Could not read game headers. %1").arg(error);
        emit stateChanged();
    });
}

void GameCatalogViewModel::search(Section section, const QString& query)
{
    if (!ready() || busy()) return;
    const auto filtered = query.trimmed();
    if (filtered == this->query(section)) return;
    state_->busy = true;
    state_->status = tr("Searching…");
    emit stateChanged();
    state_->task.submit([this, catalog = state_->catalog, section, filtered](std::stop_token stop) -> LatestTask::Completion {
        auto rows = matchingRows(*catalog, section, filtered, stop);
        return [this, catalog, section, filtered, rows = std::move(rows)] {
            state_->queries[index(section)] = filtered;
            state_->model(section).replace(catalog, rows);
            state_->busy = false;
            state_->status.clear();
            emit searchesChanged();
            emit stateChanged();
        };
    }, [this](QString error) {
        state_->busy = false;
        state_->status = tr("Search failed. %1").arg(error);
        emit searchesChanged();
        emit stateChanged();
    });
}

void GameCatalogViewModel::cancel()
{
    if (!busy()) return;
    state_->task.cancel();
    state_->busy = false;
    state_->status = tr("Cancelled");
    emit searchesChanged();
    emit stateChanged();
}

void GameCatalogViewModel::showGames(Section section, int row)
{
    const auto& model = state_->model(section);
    if (!ready() || busy() || row < 0 || row >= model.rowCount()) return;
    const auto ordinal = model.ordinal(row);
    if (section == Section::Players) {
        emit playerRequested(QString::fromUtf8(state_->catalog->players[ordinal].name));
    } else {
        const auto& key = state_->catalog->tournaments[ordinal].key;
        emit tournamentRequested(QString::fromUtf8(key.event), QString::fromUtf8(key.site), key.edition);
    }
}

}
