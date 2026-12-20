#include <ocdb/ratings_view_model.hpp>

#include <ocdb/ordo_process.hpp>
#include <ocdb/tool_locations.hpp>

#include <chesscore/rating_pool.hpp>

#include "latest_task.hpp"

#include <QAbstractTableModel>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QTemporaryDir>

#include <algorithm>
#include <stdexcept>

namespace ocdb {
namespace {

const auto executableSetting = QStringLiteral("tools/ordo");

using Pool = std::shared_ptr<const chesscore::RatingPool>;

class RatingModel final : public QAbstractTableModel {
public:
    void replace(Pool pool, QList<services::OrdoRating> ratings)
    {
        beginResetModel();
        pool_ = std::move(pool);
        ratings_ = std::move(ratings);
        endResetModel();
    }

    // The second pass changes only the margins, so the selection and scroll position stay.
    void setErrors(const QList<services::OrdoRating>& ratings)
    {
        std::vector<double> errors(pool_ ? pool_->players.size() : 0, -1);
        for (const auto& row : ratings) errors.at(static_cast<std::size_t>(row.player)) = row.error;
        for (auto& row : ratings_) row.error = errors.at(static_cast<std::size_t>(row.player));
        if (!ratings_.isEmpty())
            emit dataChanged(index(0, RatingsViewModel::Error), index(rowCount() - 1, RatingsViewModel::Error));
    }

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(ratings_.size()); }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : RatingsViewModel::ColumnCount; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal) return QAbstractTableModel::headerData(section, orientation, role);
        if (role == Qt::TextAlignmentRole && section != RatingsViewModel::Player)
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        if (role != Qt::DisplayRole) return {};
        const QStringList titles{tr("Rank"), tr("Player"), tr("Rating"), tr("Error ±"), tr("Games"), tr("Score %"), tr("Wins"),
            tr("Draws"), tr("Losses")};
        return titles.value(section);
    }

    // The user role holds the number behind the text, for sorting and export.
    QVariant data(const QModelIndex& cell, int role) const override
    {
        if (!cell.isValid() || cell.row() >= rowCount()) return {};
        const int column = cell.column();
        if (role == Qt::TextAlignmentRole && column != RatingsViewModel::Player) return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        const auto& row = ratings_.at(cell.row());
        const auto& player = pool_->players.at(static_cast<std::size_t>(row.player));
        const auto games = player.wins + player.draws + player.losses;
        if (column == RatingsViewModel::Player)
            return role == Qt::DisplayRole || role == Qt::UserRole || role == Qt::ToolTipRole ? QString::fromUtf8(player.name) : QVariant{};
        if (role != Qt::DisplayRole && role != Qt::UserRole) return {};
        const QLocale locale;
        const auto count = [&](quint32 value) { return role == Qt::UserRole ? QVariant(value) : QVariant(locale.toString(value)); };
        const auto decimal = [&](double value) {
            if (role == Qt::UserRole) return QVariant(value);
            auto plain = locale;
            plain.setNumberOptions(QLocale::OmitGroupSeparator);
            return QVariant(plain.toString(value, 'f', 1));
        };
        switch (column) {
        case RatingsViewModel::Rank: return count(static_cast<quint32>(cell.row() + 1));
        case RatingsViewModel::Rating: return decimal(row.rating);
        case RatingsViewModel::Error: return row.error >= 0 ? decimal(row.error) : QVariant{};
        case RatingsViewModel::Games: return count(games);
        case RatingsViewModel::Score: return decimal(games ? 100.0 * (player.wins + 0.5 * player.draws) / games : 0);
        case RatingsViewModel::Wins: return count(player.wins);
        case RatingsViewModel::Draws: return count(player.draws);
        case RatingsViewModel::Losses: return count(player.losses);
        default: return {};
        }
    }

private:
    Pool pool_;
    QList<services::OrdoRating> ratings_;
};

QString gameCount(quint64 count)
{
    return count == 1 ? RatingsViewModel::tr("1 game") : RatingsViewModel::tr("%1 games").arg(QLocale().toString(count));
}

QString playerCount(quint64 count)
{
    return count == 1 ? RatingsViewModel::tr("1 player") : RatingsViewModel::tr("%1 players").arg(QLocale().toString(count));
}

}

struct RatingsViewModel::State {
    explicit State(QObject& owner) : task(owner)
    {
        proxy.setSourceModel(&model);
        proxy.setSortRole(Qt::UserRole);
        proxy.setSortCaseSensitivity(Qt::CaseInsensitive);
        proxy.setSortLocaleAware(true);
    }

    QString marginStatus() const
    {
        auto text = RatingsViewModel::tr("Estimating error margins with %1 simulations…").arg(options.simulations);
        if (percent > 0) text += QStringLiteral(" %1 %").arg(percent);
        return summary + u'\n' + text;
    }

    enum class Phase { Idle, Reading, Rating, Margins };

    RatingModel model;
    QSortFilterProxyModel proxy;
    QString executable;
    QString title;
    QString status;
    QString summary;
    QString notice; // The last export, shown under the status.
    RatingOptions options;
    Pool pool;
    int anchor = -1;
    int percent = 0;
    Phase phase = Phase::Idle;
    std::shared_ptr<QTemporaryDir> folder; // Shared with the worker that writes to it.
    services::OrdoProcess process;
    LatestTask task; // Last, so its worker ends before the state it fills.
};

RatingsViewModel::RatingsViewModel(QObject* parent, const QString& executable)
    : QObject(parent), state_(std::make_unique<State>(*this))
{
    auto& state = *state_;
    state.executable = services::findTool(executable.isEmpty() ? QSettings().value(executableSetting).toString() : executable,
        {QStringLiteral("ordo.exe"), QStringLiteral("ordo-win64.exe")});
    connect(&state.process, &services::OrdoProcess::progress, this, [this](int percent) {
        auto& data = *state_;
        if (data.phase != State::Phase::Margins || percent == data.percent) return;
        data.percent = percent;
        data.status = data.marginStatus();
        emit changed();
    });
    connect(&state.process, &services::OrdoProcess::finished, this,
        [this](const QString& error, const services::OrdoResult& result) {
            auto& data = *state_;
            // Stopping can leave a finished signal in the queue.
            if (data.phase != State::Phase::Rating && data.phase != State::Phase::Margins) return;
            const bool margins = data.phase == State::Phase::Margins;
            if (!error.isEmpty()) {
                data.phase = State::Phase::Idle;
                data.status = margins ? tr("%1\nThe error margins are missing. %2").arg(data.summary, error) : error;
                data.folder.reset();
                emit changed();
                return;
            }
            const auto players = static_cast<int>(data.pool->players.size());
            if (result.ratings.isEmpty() ||
                std::ranges::any_of(result.ratings, [&](const auto& row) { return row.player < 0 || row.player >= players; })) {
                data.phase = State::Phase::Idle;
                data.status = tr("Homebase could not read the ratings from this version of Ordo.");
                data.folder.reset();
                emit changed();
                return;
            }
            if (margins) data.model.setErrors(result.ratings);
            else data.model.replace(data.pool, result.ratings);
            QStringList lines{tr("%1: %2 and %3 rated.").arg(data.title, playerCount(static_cast<quint64>(result.ratings.size())),
                gameCount(data.pool->games.size()))};
            if (!result.whiteAdvantage.isEmpty() && !result.drawRate.isEmpty())
                lines += tr("White advantage: %1. Draws between equal players: %2.").arg(result.whiteAdvantage, result.drawRate);
            if (data.pool->other_players)
                lines += (data.options.minimumGames > 1
                    ? tr("Left out: %1 with too few games, or without results that connect them both ways to the rated group, with %2.")
                    : tr("Left out: %1 without results that connect them both ways to the rated group, with %2."))
                    .arg(playerCount(data.pool->other_players), gameCount(data.pool->other_games));
            if (const auto skipped = data.pool->unfinished + data.pool->unnamed)
                lines += tr("Skipped: %1 without a result or a player name.").arg(gameCount(skipped));
            data.summary = lines.join(u'\n');
            data.status = data.summary;
            data.phase = State::Phase::Idle;
            if (!margins && data.options.simulations > 0) {
                data.phase = State::Phase::Margins;
                data.percent = 0;
                data.status = data.marginStatus();
                data.process.start({data.executable, data.folder->path(), data.options.average, data.anchor, data.options.simulations});
            } else {
                data.folder.reset();
            }
            emit changed();
        }, Qt::QueuedConnection);
}

RatingsViewModel::~RatingsViewModel() = default;

QAbstractItemModel* RatingsViewModel::model() const { return &state_->proxy; }
QString RatingsViewModel::executable() const { return state_->executable; }
bool RatingsViewModel::busy() const { return state_->phase != State::Phase::Idle; }

QString RatingsViewModel::status() const
{
    return state_->status.isEmpty() || state_->notice.isEmpty() ? state_->status + state_->notice : state_->status + u'\n' + state_->notice;
}

void RatingsViewModel::setExecutable(const QString& path)
{
    if (busy() || path.isEmpty() || path == state_->executable) return;
    state_->executable = path;
    QSettings().setValue(executableSetting, path);
    emit changed();
}

void RatingsViewModel::calculate(RatingSource source, const RatingOptions& options)
{
    auto& state = *state_;
    if (busy() || !source.sources) return;
    if (!QFileInfo(state.executable).isFile()) {
        state.status = tr("Choose the Ordo program first.");
        emit changed();
        return;
    }
    state.folder = std::make_shared<QTemporaryDir>();
    if (!state.folder->isValid()) {
        state.folder.reset();
        state.status = tr("Could not create a temporary folder for the calculation.");
        emit changed();
        return;
    }
    state.phase = State::Phase::Reading;
    state.notice.clear();
    state.options = options;
    state.title = source.title;
    state.status = tr("Reading results…");
    const auto anchorName = options.anchor.trimmed();
    const auto fail = [this](const QString& error) {
        state_->phase = State::Phase::Idle;
        state_->folder.reset();
        state_->status = error;
        emit changed();
    };
    state.task.submit([this, source = std::move(source), anchorName, fail, folder = state.folder,
                             minimum = static_cast<std::uint32_t>(std::max(1, options.minimumGames))](std::stop_token stop) -> LatestTask::Completion {
        auto built = chesscore::build_rating_pool(*source.sources, source.selection.get(), minimum, stop);
        if (!built) throw std::runtime_error(built.error());
        const auto pool = std::make_shared<const chesscore::RatingPool>(std::move(*built));
        if (pool->games.empty())
            return [fail, minimum] {
                fail(minimum > 1 ? tr("These games have no group of players to compare with at least %1 games each. Try a lower minimum.").arg(minimum)
                                 : tr("These games have no group of players to compare. Each player needs a draw, or both a win and a loss, "
                                      "in results that connect the group."));
            };
        int anchor = -1;
        if (!anchorName.isEmpty()) {
            const auto found = std::ranges::find(pool->players, anchorName.toStdString(), &chesscore::RatedPlayer::name);
            if (found == pool->players.end())
                return [fail, anchorName] { fail(tr("%1 is not among the players that can be rated. Enter the name as it appears in the games.").arg(anchorName)); };
            anchor = static_cast<int>(found - pool->players.begin());
        }
        const auto written = chesscore::write_rating_games(*pool, folder->filePath(QStringLiteral("games.pgn")).toStdWString(), stop);
        if (!written) throw std::runtime_error(written.error());
        return [this, pool, anchor] {
            auto& data = *state_;
            data.pool = pool;
            data.anchor = anchor;
            data.phase = State::Phase::Rating;
            data.status = tr("Rating %1 from %2…").arg(playerCount(pool->players.size()), gameCount(pool->games.size()));
            data.process.start({data.executable, data.folder->path(), data.options.average, anchor, 0});
            emit changed();
        };
    }, fail);
    emit changed();
}

void RatingsViewModel::stop()
{
    auto& state = *state_;
    if (!busy()) return;
    const bool margins = state.phase == State::Phase::Margins;
    state.task.cancel();
    state.process.stop();
    state.folder.reset();
    state.phase = State::Phase::Idle;
    state.status = margins ? tr("%1\nStopped before the error margins were ready.").arg(state.summary) : tr("Cancelled.");
    emit changed();
}

void RatingsViewModel::clear()
{
    stop();
    state_->model.replace({}, {});
    state_->pool.reset();
    state_->status.clear();
    state_->notice.clear();
    emit changed();
}

void RatingsViewModel::requestGames(int row)
{
    const auto index = state_->proxy.index(row, Player);
    if (index.isValid()) emit playerRequested(index.data(Qt::UserRole).toString());
}

void RatingsViewModel::exportCsv(const QString& path)
{
    auto& rows = state_->proxy;
    QSaveFile file(path);
    bool ok = file.open(QIODevice::WriteOnly);
    QByteArray text("\xEF\xBB\xBFRank,Player,Rating,Error,Games,Score %,Wins,Draws,Losses\r\n"); // The mark makes spreadsheets read UTF-8.
    for (int row = 0; ok && row < rows.rowCount(); ++row) {
        for (int column = 0; column < ColumnCount; ++column) {
            if (column) text += ',';
            const auto value = rows.index(row, column).data(Qt::UserRole);
            if (column == Player) text += '"' + value.toString().replace(u'"', QStringLiteral("\"\"")).toUtf8() + '"';
            else if (value.typeId() == QMetaType::Double) text += QByteArray::number(value.toDouble(), 'f', 1);
            else text += value.toByteArray();
        }
        text += "\r\n";
        if (text.size() > 1024 * 1024) {
            ok = file.write(text) == text.size();
            text.clear();
        }
    }
    ok = ok && file.write(text) == text.size() && file.commit();
    state_->notice = ok ? tr("Saved %1 to %2.").arg(playerCount(static_cast<quint64>(rows.rowCount())), QFileInfo(path).fileName())
        : tr("Could not save %1.").arg(QFileInfo(path).fileName());
    emit changed();
}

}
