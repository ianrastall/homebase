#include <ocdb/crosstable_view_model.hpp>

#include <chesscore/crosstable.hpp>

#include "latest_task.hpp"

#include <QAbstractTableModel>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>

#include <algorithm>
#include <stdexcept>

namespace ocdb {
namespace {

constexpr std::size_t maximumPlayers = 2000;

struct Cell {
    int column;
    QString text;
    std::vector<std::size_t> games;
};

struct Table {
    chesscore::Crosstable data;
    std::vector<std::vector<Cell>> results; // One list per player, sorted by column.
    QStringList columns; // Titles of the result columns.
    bool opponents = true;
    bool elo = false;
    int characters = 0;
};

QString points(quint64 half)
{
    const auto whole = half / 2;
    const QString fraction = half % 2 ? QString(QChar(0xbd)) : QString{};
    return whole || fraction.isEmpty() ? QString::number(whole) + fraction : fraction;
}

unsigned halfPoints(const chesscore::CrosstableGame& game, bool white)
{
    return white ? game.white_half_points : 2u - game.white_half_points;
}

void addResults(Table& table, std::stop_token stop)
{
    const auto& games = table.data.games;
    const auto players = table.data.players.size();
    table.results.resize(players);
    const auto add = [&](std::size_t game, int whiteColumn, int blackColumn) {
        if ((game & 4095) == 0 && stop.stop_requested()) throw std::runtime_error("crosstable cancelled");
        table.results[games[game].white].push_back({whiteColumn, {}, {game}});
        table.results[games[game].black].push_back({blackColumn, {}, {game}});
    };
    if (table.opponents) {
        for (std::size_t i = 1; i <= players; ++i) table.columns.append(QString::number(i));
        for (std::size_t i = 0; i < games.size(); ++i) add(i, static_cast<int>(games[i].black), static_cast<int>(games[i].white));
    } else if (!games.empty() && games.front().round == 0) {
        // Without round numbers, each player's games are counted in order.
        std::size_t last = 0;
        for (std::size_t i = 0; i < games.size(); ++i) {
            add(i, static_cast<int>(table.results[games[i].white].size()), static_cast<int>(table.results[games[i].black].size()));
            last = std::max({last, table.results[games[i].white].size(), table.results[games[i].black].size()});
        }
        for (std::size_t i = 1; i <= last; ++i) table.columns.append(QString::number(i));
    } else {
        for (std::size_t i = 0; i < games.size(); ++i) {
            if (i == 0 || games[i].round != games[i - 1].round)
                table.columns.append(games[i].round ? QString::number(games[i].round) : QStringLiteral("?"));
            add(i, static_cast<int>(table.columns.size()) - 1, static_cast<int>(table.columns.size()) - 1);
        }
    }

    for (std::size_t player = 0; player < players; ++player) {
        auto entries = std::move(table.results[player]);
        std::ranges::stable_sort(entries, {}, &Cell::column);
        auto& row = table.results[player];
        row.clear();
        for (auto& entry : entries) {
            if (!row.empty() && row.back().column == entry.column) row.back().games.push_back(entry.games.front());
            else row.push_back(std::move(entry));
        }
        for (auto& cell : row) {
            QStringList parts;
            quint64 half = 0, finished = 0;
            const bool total = cell.games.size() > 4;
            for (const auto index : cell.games) {
                const auto& game = games[index];
                const bool white = game.white == player;
                const auto score = halfPoints(game, white);
                if (game.finished) {
                    ++finished;
                    half += score;
                }
                if (total) continue;
                const auto text = game.finished ? points(score) : QStringLiteral("*");
                parts.append(table.opponents ? text
                    : QStringLiteral("%1%2%3").arg((white ? game.black : game.white) + 1).arg(white ? u'w' : u'b').arg(text));
            }
            cell.text = total ? QStringLiteral("%1/%2").arg(points(half)).arg(finished)
                : parts.join(table.opponents ? QString{} : QStringLiteral(" "));
            table.characters = std::max(table.characters, static_cast<int>(cell.text.size()));
        }
    }
}

// Number, player, Elo, points, results, games, tie-break, performance. The Elo and performance columns need ratings.
class CrosstableModel final : public QAbstractTableModel {
public:
    void replace(std::shared_ptr<const Table> table)
    {
        beginResetModel();
        table_ = std::move(table);
        endResetModel();
    }

    const Table* table() const { return table_.get(); }
    int firstResult() const { return table_ && table_->elo ? 4 : 3; }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() || !table_ ? 0 : static_cast<int>(table_->data.players.size());
    }

    int columnCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() || !table_ ? 0 : firstResult() + static_cast<int>(table_->columns.size()) + (table_->elo ? 3 : 2);
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || section < 0 || section >= columnCount())
            return QAbstractTableModel::headerData(section, orientation, role);
        const auto type = kind(section);
        const bool roundRobin = table_->data.round_robin;
        if (role == Qt::TextAlignmentRole) return alignment(type);
        if (role == Qt::ToolTipRole) {
            if (type == Kind::Result && table_->opponents) return playerName(section - firstResult());
            if (type == Kind::TieBreak) return roundRobin ? tr("The points of each opponent, multiplied by the score against them")
                : tr("The points of all opponents");
            if (type == Kind::Performance) return tr("The rating that predicts this score against the rated opponents");
        }
        if (role != Qt::DisplayRole) return {};
        switch (type) {
        case Kind::Number: return tr("No.");
        case Kind::Player: return tr("Player");
        case Kind::Elo: return tr("Elo");
        case Kind::Points: return tr("Points");
        case Kind::Result: return table_->columns[section - firstResult()];
        case Kind::Games: return tr("Games");
        case Kind::TieBreak: return roundRobin ? tr("Sonneborn-Berger") : tr("Buchholz");
        case Kind::Performance: return tr("Performance");
        }
        return {};
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= rowCount()) return {};
        const auto type = kind(index.column());
        if (role == Qt::TextAlignmentRole) return alignment(type);
        if (role == Qt::ToolTipRole) {
            if (type == Kind::Player) return playerName(index.row());
            const auto* found = cell(index.row(), index.column());
            return found ? tooltip(*found) : QVariant{};
        }
        if (role != Qt::DisplayRole) return {};
        const auto& player = table_->data.players[static_cast<std::size_t>(index.row())];
        switch (type) {
        case Kind::Number: return index.row() + 1;
        case Kind::Player: return playerName(index.row());
        case Kind::Elo: return player.elo ? QVariant(player.elo) : QVariant{};
        case Kind::Points: return points(player.half_points);
        case Kind::Games: return player.games;
        case Kind::TieBreak: return QString::number(player.tiebreak, 'f', table_->data.round_robin ? 2 : 1);
        case Kind::Performance: return player.performance ? QVariant(player.performance) : QVariant{};
        case Kind::Result:
            if (const auto* found = cell(index.row(), index.column())) return found->text;
            if (table_->opponents && index.column() - firstResult() == index.row()) return QString(QChar(0xd7));
            return {};
        }
        return {};
    }

    const Cell* cell(int row, int column) const
    {
        if (row < 0 || row >= rowCount() || column < 0 || column >= columnCount() || kind(column) != Kind::Result) return nullptr;
        const auto& results = table_->results[static_cast<std::size_t>(row)];
        const auto found = std::ranges::lower_bound(results, column - firstResult(), {}, &Cell::column);
        return found != results.end() && found->column == column - firstResult() ? &*found : nullptr;
    }

    QString description(std::size_t index) const
    {
        const auto& game = table_->data.games[index];
        const auto score = !game.finished ? QStringLiteral("*") : game.white_half_points == 2 ? QStringLiteral("1-0")
            : game.white_half_points == 1 ? QStringLiteral("½-½") : QStringLiteral("0-1");
        const auto text = tr("%1 – %2  %3").arg(playerName(static_cast<int>(game.white)), playerName(static_cast<int>(game.black)), score);
        return game.round ? tr("Round %1: %2").arg(QString::number(game.round), text) : text;
    }

private:
    enum class Kind { Number, Player, Elo, Points, Result, Games, TieBreak, Performance };

    Kind kind(int column) const
    {
        const int first = firstResult();
        if (column < 2) return column == 0 ? Kind::Number : Kind::Player;
        if (column < first) return column == first - 1 ? Kind::Points : Kind::Elo;
        const auto after = column - first - static_cast<int>(table_->columns.size());
        return after < 0 ? Kind::Result : after == 0 ? Kind::Games : after == 1 ? Kind::TieBreak : Kind::Performance;
    }

    static QVariant alignment(Kind kind)
    {
        return static_cast<int>(kind == Kind::Player ? Qt::AlignLeft | Qt::AlignVCenter
            : kind == Kind::Result ? Qt::AlignHCenter | Qt::AlignVCenter : Qt::AlignRight | Qt::AlignVCenter);
    }

    QString playerName(int row) const { return QString::fromUtf8(table_->data.players[static_cast<std::size_t>(row)].name); }

    QString tooltip(const Cell& found) const
    {
        QStringList lines;
        for (const auto index : found.games) {
            if (lines.size() == 12) {
                lines.append(QStringLiteral("…"));
                break;
            }
            lines.append(description(index));
        }
        return lines.join(u'\n');
    }

    std::shared_ptr<const Table> table_;
};

QString describe(const Table& table, const QString& title)
{
    const QLocale locale;
    const auto& data = table.data;
    if (data.too_many_players) {
        return CrosstableViewModel::tr("%1 has more than %2 players. Filter the Games tab to one event, or choose one in the Tournaments tab.")
            .arg(title, locale.toString(static_cast<quint64>(maximumPlayers)));
    }
    if (data.games.empty()) return CrosstableViewModel::tr("No games between two named players are listed.");
    const auto players = CrosstableViewModel::tr("%1 players").arg(locale.toString(static_cast<quint64>(data.players.size())));
    const auto games = data.games.size() == 1 ? CrosstableViewModel::tr("1 game")
        : CrosstableViewModel::tr("%1 games").arg(locale.toString(static_cast<quint64>(data.games.size())));
    auto text = CrosstableViewModel::tr("%1: %2, %3. Equal points are ordered by %4.").arg(title, players, games,
        data.round_robin ? CrosstableViewModel::tr("Sonneborn-Berger") : CrosstableViewModel::tr("Buchholz"));
    if (data.unnamed) {
        text += u' ' + (data.unnamed == 1 ? CrosstableViewModel::tr("1 game without two player names is left out.")
            : CrosstableViewModel::tr("%1 games without two player names are left out.").arg(locale.toString(static_cast<quint64>(data.unnamed))));
    }
    return text;
}

}

struct CrosstableViewModel::State {
    explicit State(QObject& owner) : task(owner) {}

    CrosstableModel model;
    ListedGames listed;
    std::shared_ptr<const std::vector<chesscore::GameSource>> shownSources;
    Layout layout = Layout::Automatic;
    QString status;
    QString notice; // The last export, shown under the status.
    bool active = false;
    bool stale = false;
    bool busy = false;
    LatestTask task; // Last, so its worker ends before the state it fills.
};

CrosstableViewModel::CrosstableViewModel(QObject* parent) : QObject(parent), state_(std::make_unique<State>(*this)) {}
CrosstableViewModel::~CrosstableViewModel() = default;

QAbstractItemModel* CrosstableViewModel::model() const { return &state_->model; }
bool CrosstableViewModel::busy() const { return state_->busy; }
CrosstableViewModel::Layout CrosstableViewModel::layout() const { return state_->layout; }

QString CrosstableViewModel::status() const
{
    return state_->notice.isEmpty() ? state_->status : state_->status + u'\n' + state_->notice;
}

CrosstableViewModel::ResultColumns CrosstableViewModel::resultColumns() const
{
    const auto* table = state_->model.table();
    return table ? ResultColumns{state_->model.firstResult(), static_cast<int>(table->columns.size()), table->characters} : ResultColumns{};
}

void CrosstableViewModel::setLayout(Layout layout)
{
    if (layout == state_->layout) return;
    state_->layout = layout;
    state_->stale = true;
    if (state_->active) load();
}

void CrosstableViewModel::setGames(ListedGames games)
{
    auto& state = *state_;
    // Sorting and paging leave the listed games as they were.
    if (games.sources == state.listed.sources && games.selection == state.listed.selection && games.title == state.listed.title) return;
    state.listed = std::move(games);
    state.stale = true;
    if (state.active) load();
}

void CrosstableViewModel::setActive(bool active)
{
    state_->active = active;
    if (active && state_->stale) load();
}

void CrosstableViewModel::load()
{
    auto& state = *state_;
    state.stale = false;
    if (!state.listed.sources) return;
    state.busy = true;
    state.status = tr("Building the crosstable…");
    state.notice.clear();
    emit changed();
    state.task.submit([this, listed = state.listed, layout = state.layout](std::stop_token stop) -> LatestTask::Completion {
        auto built = chesscore::build_crosstable(*listed.sources, listed.selection.get(), maximumPlayers, stop);
        if (!built) throw std::runtime_error(built.error());
        auto table = std::make_shared<Table>();
        table->data = std::move(*built);
        table->opponents = layout == Layout::Opponents || (layout == Layout::Automatic && table->data.round_robin);
        table->elo = std::ranges::any_of(table->data.players, [](const auto& player) { return player.elo != 0; });
        addResults(*table, stop);
        return [this, table = std::shared_ptr<const Table>(std::move(table)), listed] {
            auto& data = *state_;
            data.busy = false;
            data.shownSources = listed.sources;
            data.status = describe(*table, listed.title);
            data.model.replace(table->data.players.empty() ? nullptr : table);
            emit changed();
        };
    }, [this](const QString& error) {
        state_->busy = false;
        state_->model.replace(nullptr);
        state_->status = tr("Could not build the crosstable. %1").arg(error);
        emit changed();
    });
}

QStringList CrosstableViewModel::games(int row, int column) const
{
    QStringList descriptions;
    if (const auto* found = state_->model.cell(row, column))
        for (const auto index : found->games) descriptions.append(state_->model.description(index));
    return descriptions;
}

void CrosstableViewModel::openGame(int row, int column, int game)
{
    const auto* found = state_->model.cell(row, column);
    if (!found || game < 0 || static_cast<std::size_t>(game) >= found->games.size()) return;
    quint64 ordinal = state_->model.table()->data.games[found->games[static_cast<std::size_t>(game)]].ordinal;
    const auto sources = state_->shownSources; // Opening a game may replace the table.
    for (const auto& source : *sources) {
        if (ordinal < source.games) {
            emit gameRequested(source, ordinal);
            return;
        }
        ordinal -= source.games;
    }
}

QString CrosstableViewModel::tabSeparated() const
{
    const auto& model = state_->model;
    QStringList lines;
    for (int row = -1; row < model.rowCount(); ++row) {
        QStringList cells;
        for (int column = 0; column < model.columnCount(); ++column) {
            const auto value = row < 0 ? model.headerData(column, Qt::Horizontal, Qt::DisplayRole) : model.index(row, column).data();
            cells.append(value.toString().simplified());
        }
        lines.append(cells.join(u'\t'));
    }
    return lines.join(u'\n');
}

void CrosstableViewModel::exportCsv(const QString& path)
{
    const auto& model = state_->model;
    QSaveFile file(path);
    bool ok = file.open(QIODevice::WriteOnly);
    QByteArray text("\xEF\xBB\xBF"); // The mark makes spreadsheets read UTF-8.
    for (int row = -1; ok && row < model.rowCount(); ++row) {
        for (int column = 0; column < model.columnCount(); ++column) {
            const auto value = row < 0 ? model.headerData(column, Qt::Horizontal, Qt::DisplayRole) : model.index(row, column).data();
            if (column) text += ',';
            text += '"' + value.toString().replace(u'"', QStringLiteral("\"\"")).toUtf8() + '"';
        }
        text += "\r\n";
        if (text.size() > 1024 * 1024) {
            ok = file.write(text) == text.size();
            text.clear();
        }
    }
    ok = ok && file.write(text) == text.size() && file.commit();
    state_->notice = ok ? tr("Saved the crosstable to %1.").arg(QFileInfo(path).fileName())
        : tr("Could not save %1.").arg(QFileInfo(path).fileName());
    emit changed();
}

}
