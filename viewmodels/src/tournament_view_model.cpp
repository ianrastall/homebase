#include <ocdb/tournament_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <QAbstractTableModel>
#include <QCoreApplication>
#include <QDir>
#include <QHash>
#include <QLocale>
#include <QSet>
#include <QSettings>
#include <QStandardItemModel>
#include <QStandardPaths>

#include <algorithm>

namespace ocdb {
namespace {

using services::TournamentSetup;

struct Result {
    int id;
    int white;
    int black;
    QString outcome;
    int plies = -1;
    QString reason;
    bool done = false;
};

struct Score {
    QString name;
    int wins = 0;
    int draws = 0;
    int losses = 0;
    [[nodiscard]] int games() const { return wins + draws + losses; }
    [[nodiscard]] int pointsTwice() const { return wins * 2 + draws; }
};

class ResultTable final : public QAbstractTableModel {
public:
    int rowCount(const QModelIndex& parent) const override { return parent.isValid() ? 0 : static_cast<int>(rows_.size()); }
    int columnCount(const QModelIndex& parent) const override { return parent.isValid() ? 0 : 6; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        const QStringList headings{tr("Game"), tr("White"), tr("Black"), tr("Result"), tr("Plies"), tr("Termination")};
        return orientation == Qt::Horizontal && role == Qt::DisplayRole ? QVariant(headings.value(section)) : QVariant{};
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::ToolTipRole)) return {};
        const auto& game = rows_.at(index.row());
        switch (index.column()) {
        case 0: return game.id;
        case 1: return names_.at(game.white);
        case 2: return names_.at(game.black);
        case 3: return game.outcome;
        case 4: return game.plies < 0 ? QVariant{} : QVariant(game.plies);
        case 5: return game.reason;
        default: return {};
        }
    }

    void reset(QStringList names)
    {
        beginResetModel();
        names_ = std::move(names);
        rows_.clear();
        index_.clear();
        endResetModel();
    }

    void started(int id, int white, int black)
    {
        if (index_.contains(id)) return;
        const auto row = static_cast<int>(rows_.size());
        beginInsertRows({}, row, row);
        index_.insert(id, row);
        rows_.append({id, white, black, tr("Playing"), -1, {}, false});
        endInsertRows();
    }

    const Result* ended(int id, const QString& result, int plies, const QString& reason)
    {
        const int row = index_.value(id, -1);
        if (row < 0 || rows_[row].done) return nullptr;
        auto& game = rows_[row];
        game.done = true;
        game.outcome = result;
        game.plies = plies;
        game.reason = reason;
        emit dataChanged(index(row, 3), index(row, 5));
        return &game;
    }

    void stopPlaying()
    {
        for (auto& game : rows_) {
            if (!game.done) {
                game.done = true;
                game.outcome = tr("Interrupted");
            }
        }
        if (!rows_.isEmpty()) emit dataChanged(index(0, 3), index(static_cast<int>(rows_.size()) - 1, 5));
    }

private:
    QStringList names_;
    QList<Result> rows_;
    QHash<int, int> index_;
};

TournamentSetup loadSetup()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("tournament"));
    TournamentSetup setup;
    setup.baseMilliseconds = settings.value(QStringLiteral("baseMs"), setup.baseMilliseconds).toInt();
    setup.incrementMilliseconds = settings.value(QStringLiteral("incrementMs"), setup.incrementMilliseconds).toInt();
    setup.rounds = settings.value(QStringLiteral("rounds"), setup.rounds).toInt();
    setup.concurrency = settings.value(QStringLiteral("concurrency"), setup.concurrency).toInt();
    const auto names = settings.value(QStringLiteral("engineNames")).toStringList();
    const auto paths = settings.value(QStringLiteral("enginePaths")).toStringList();
    for (int i = 0; i < std::min(names.size(), paths.size()); ++i) setup.engines.append({names[i], paths[i]});
    if (setup.engines.isEmpty()) {
        const auto path = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("stockfish.exe"));
        setup.engines = {{QStringLiteral("Stockfish A"), path}, {QStringLiteral("Stockfish B"), path}};
    }
    return setup;
}

void storeSetup(const TournamentSetup& setup)
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("tournament"));
    settings.setValue(QStringLiteral("baseMs"), setup.baseMilliseconds);
    settings.setValue(QStringLiteral("incrementMs"), setup.incrementMilliseconds);
    settings.setValue(QStringLiteral("rounds"), setup.rounds);
    settings.setValue(QStringLiteral("concurrency"), setup.concurrency);
    QStringList names, paths;
    for (const auto& engine : setup.engines) {
        names.append(engine.name);
        paths.append(engine.executable);
    }
    settings.setValue(QStringLiteral("engineNames"), names);
    settings.setValue(QStringLiteral("enginePaths"), paths);
}

}

struct TournamentViewModel::State {
    WorkspaceViewModel& workspace;
    QString executable;
    QString root;
    TournamentSetup setup = loadSetup();
    ResultTable results;
    QStandardItemModel standings;
    QList<Score> scores;
    QHash<QString, int> engineIndex;
    QString status, run, importError;
    bool running = false;
    bool stopping = false;
    int completed = 0;
    int total = 0;
    int imported = 0;
    services::FastchessProcess process;

    State(WorkspaceViewModel& owner, QString binary, QString output)
        : workspace(owner), executable(std::move(binary)), root(std::move(output))
    {
        standings.setHorizontalHeaderLabels({tr("Rank"), tr("Engine"), tr("Played"), tr("Wins"), tr("Draws"), tr("Losses"), tr("Points")});
        status = tr("Set up engines and a time control to start a round-robin tournament.");
    }

    void showScores()
    {
        auto ranked = scores;
        std::ranges::stable_sort(ranked, std::greater{}, &Score::pointsTwice);
        standings.setRowCount(static_cast<int>(ranked.size()));
        int rank = 1;
        for (int row = 0; row < ranked.size(); ++row) {
            const auto& score = ranked[row];
            if (row == 0 || score.pointsTwice() != ranked[row - 1].pointsTwice()) rank = row + 1;
            const QVariantList values{rank, score.name, score.games(), score.wins, score.draws, score.losses,
                QLocale().toString(score.pointsTwice() / 2.0, 'f', score.pointsTwice() % 2)};
            for (int column = 0; column < values.size(); ++column) standings.setData(standings.index(row, column), values[column]);
        }
    }

    void handle(const QList<QJsonObject>& events)
    {
        bool scored = false;
        for (const auto& event : events) {
            const auto type = event.value(QStringLiteral("event")).toString();
            const int id = event.value(QStringLiteral("game")).toInt();
            if (type == QStringLiteral("tournament_started")) {
                total = event.value(QStringLiteral("total_games")).toInt(total);
                if (!stopping) status = tr("Tournament running");
            } else if (type == QStringLiteral("game_started")) {
                const int white = engineIndex.value(event.value(QStringLiteral("white")).toString(), -1);
                const int black = engineIndex.value(event.value(QStringLiteral("black")).toString(), -1);
                if (id > 0 && white >= 0 && black >= 0 && white != black) results.started(id, white, black);
            } else if (type == QStringLiteral("game_finished")) {
                const auto outcome = event.value(QStringLiteral("result")).toString();
                const auto* game = results.ended(id, outcome, event.value(QStringLiteral("plies")).toInt(-1),
                    event.value(QStringLiteral("reason")).toString());
                if (!game) continue;
                auto& white = scores[game->white];
                auto& black = scores[game->black];
                if (outcome == QStringLiteral("1-0")) { ++white.wins; ++black.losses; }
                else if (outcome == QStringLiteral("0-1")) { ++black.wins; ++white.losses; }
                else if (outcome == QStringLiteral("1/2-1/2")) { ++white.draws; ++black.draws; }
                else continue;
                ++completed;
                scored = true;
            } else if (type == QStringLiteral("game_aborted")) {
                results.ended(id, tr("Interrupted"), -1, event.value(QStringLiteral("reason")).toString());
            }
        }
        if (scored) showScores();
    }
};

TournamentViewModel::TournamentViewModel(WorkspaceViewModel& workspace, QObject* parent, const QString& executable, const QString& outputRoot)
    : QObject(parent), state_(std::make_unique<State>(workspace,
        executable.isEmpty() ? QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("fastchess.exe")) : executable,
        outputRoot.isEmpty() ? QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("tournaments")) : outputRoot))
{
    using Engine = services::FastchessProcess;
    connect(&state_->process, &Engine::directoryReady, this, [this](const QString& directory) { state_->run = directory; emit changed(); });
    connect(&state_->process, &Engine::outputReady, this, &TournamentViewModel::logText);
    connect(&state_->process, &Engine::eventsReady, this, [this](const auto& events) { state_->handle(events); emit changed(); });
    connect(&state_->process, &Engine::gamesReady, this, [this](const QByteArray& pgn, int count) {
        state_->workspace.queueTournamentGames(state_->run, pgn, count);
    });
    connect(&state_->process, &Engine::finished, this, [this](bool cancelled, const QString& error) {
        state_->running = state_->stopping = false;
        state_->results.stopPlaying();
        state_->status = !error.isEmpty() ? error : cancelled ? tr("Tournament stopped") : tr("Tournament completed");
        emit changed();
    });
    connect(&workspace, &WorkspaceViewModel::tournamentGamesImported, this, [this](const QString& run, int games, const QString& error) {
        if (run != state_->run) return;
        state_->imported += games;
        if (!error.isEmpty()) state_->importError = tr("Clipbase import failed. %1 The PGN is in the run folder.").arg(error);
        emit changed();
    });
}

TournamentViewModel::~TournamentViewModel() = default;
QAbstractItemModel* TournamentViewModel::results() const { return &state_->results; }
QAbstractItemModel* TournamentViewModel::standings() const { return &state_->standings; }
TournamentSetup TournamentViewModel::setup() const { return state_->setup; }
const QString& TournamentViewModel::status() const { return state_->status; }
const QString& TournamentViewModel::runDirectory() const { return state_->run; }
bool TournamentViewModel::running() const { return state_->running; }
bool TournamentViewModel::stopping() const { return state_->stopping; }
int TournamentViewModel::completed() const { return state_->completed; }
int TournamentViewModel::total() const { return state_->total; }
int TournamentViewModel::imported() const { return state_->imported; }
const QString& TournamentViewModel::importError() const { return state_->importError; }

void TournamentViewModel::start(TournamentSetup setup)
{
    if (running()) return;
    QStringList names;
    QSet<QString> unique;
    for (auto& engine : setup.engines) {
        engine.name = engine.name.trimmed();
        names.append(engine.name);
        if (!engine.name.isEmpty() && engine.name.size() <= 120 && !engine.name.contains(u'\n') && !engine.name.contains(u'\r') &&
            !engine.name.contains(QChar::Null) && !engine.executable.isEmpty()) unique.insert(engine.name.toCaseFolded());
    }
    if (names.size() < 2 || names.size() > 16 || unique.size() != names.size() || setup.rounds < 1 || setup.rounds > 1000 ||
        setup.baseMilliseconds < 100 || setup.incrementMilliseconds < 0 || setup.concurrency < 1 || setup.concurrency > 16) {
        state_->status = tr("Choose two to sixteen engines with unique single-line names and a valid time control.");
        emit changed();
        return;
    }
    storeSetup(setup);
    state_->setup = setup;
    state_->results.reset(names);
    state_->engineIndex.clear();
    state_->scores.clear();
    for (int i = 0; i < names.size(); ++i) {
        state_->engineIndex.insert(QStringLiteral("Engine-%1").arg(i + 1), i);
        state_->scores.append({names[i]});
    }
    state_->showScores();
    state_->running = true;
    state_->status = tr("Starting fastchess…");
    state_->run.clear();
    state_->importError.clear();
    state_->completed = state_->imported = 0;
    state_->total = static_cast<int>(names.size() * (names.size() - 1)) * setup.rounds;
    emit started();
    emit changed();
    state_->process.start(state_->executable, state_->root, setup);
}

void TournamentViewModel::stop()
{
    if (!running() || stopping()) return;
    state_->stopping = true;
    state_->status = tr("Stopping tournament…");
    state_->process.stop();
    emit changed();
}

}
