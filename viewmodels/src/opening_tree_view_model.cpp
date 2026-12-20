#include <ocdb/opening_tree_view_model.hpp>
#include <ocdb/game_preview_view_model.hpp>

#include <chesscore/opening_tree.hpp>
#include "latest_task.hpp"

#include <QLocale>
#include <QTimer>

#include <algorithm>
#include <deque>
#include <stdexcept>

namespace ocdb {
namespace {

using Tree = std::shared_ptr<const chesscore::OpeningTree>;
using Sources = std::shared_ptr<const std::vector<chesscore::GameSource>>;

struct Entry {
    chesscore::PositionQuery query;
    Tree tree;
};

}

struct OpeningTreeViewModel::State {
    explicit State(OpeningTreeViewModel& owner, GamePreviewViewModel& game) : board(game), task(owner) {}
    GamePreviewViewModel& board;
    Sources sources;
    QString title;
    QString message;
    std::shared_ptr<const chesscore::PositionIndex> index;
    std::deque<Entry> cache;
    chesscore::PositionQuery query;
    Tree tree;
    bool active = false;
    bool indexing = false;
    bool busy = false;
    int progress = 0;
    QTimer delay;
    LatestTask task;
};

OpeningTreeViewModel::OpeningTreeViewModel(GamePreviewViewModel& board)
    : state_(std::make_unique<State>(*this, board))
{
    state_->delay.setSingleShot(true);
    state_->delay.setInterval(120);
    connect(&state_->delay, &QTimer::timeout, this, &OpeningTreeViewModel::start);
    connect(&board, &GamePreviewViewModel::gameChanged, this, &OpeningTreeViewModel::follow);
    connect(&board, &GamePreviewViewModel::positionChanged, this, &OpeningTreeViewModel::follow);
    connect(&board, &GamePreviewViewModel::editorChanged, this, [this] {
        if (state_->active) emit changed();
    });
}

OpeningTreeViewModel::~OpeningTreeViewModel() = default;

void OpeningTreeViewModel::setSources(Sources sources, QString title)
{
    state_->sources = std::move(sources);
    state_->title = std::move(title);
    refresh();
}

QString OpeningTreeViewModel::source() const { return state_->title; }
bool OpeningTreeViewModel::busy() const { return state_->busy; }
int OpeningTreeViewModel::progress() const { return state_->progress; }
bool OpeningTreeViewModel::ready() const { return state_->tree != nullptr; }
quint64 OpeningTreeViewModel::matches() const { return ready() ? state_->tree->matches.size() : 0; }
const chesscore::PositionQuery& OpeningTreeViewModel::query() const { return state_->query; }
Tree OpeningTreeViewModel::result() const { return state_->tree; }

QString OpeningTreeViewModel::status() const
{
    if (!ready()) return state_->message;
    if (!matches()) return tr("No games reached this position.");
    return tr("%1 games · %2 ended here").arg(QLocale().toString(matches()), QLocale().toString(state_->tree->ended));
}

QList<QStringList> OpeningTreeViewModel::rows() const
{
    QList<QStringList> rows;
    if (!ready()) return rows;
    const QLocale locale;
    for (const auto& move : state_->tree->moves) {
        const auto finished = move.games() - move.unfinished;
        const auto score = finished ? locale.toString(100.0 * (move.white + move.draws * 0.5) / finished, 'f', 1) + '%'
                                    : QStringLiteral("—");
        rows.append(QStringList{QString::fromStdString(move.san), locale.toString(move.games()), score,
            locale.toString(move.white), locale.toString(move.draws), locale.toString(move.black), locale.toString(move.unfinished)});
    }
    return rows;
}

void OpeningTreeViewModel::setActive(bool active)
{
    if (active == state_->active) return;
    state_->active = active;
    if (active) follow();
    else cancel();
}

void OpeningTreeViewModel::refresh()
{
    state_->task.cancel();
    state_->delay.stop();
    state_->indexing = state_->busy = false;
    state_->index.reset();
    state_->cache.clear();
    state_->query = {};
    state_->tree.reset();
    follow();
}

void OpeningTreeViewModel::cancel()
{
    state_->delay.stop();
    state_->task.cancel();
    state_->indexing = state_->busy = false;
    state_->query = {};
    state_->tree.reset();
    state_->message = tr("Search cancelled.");
    emit changed();
}

void OpeningTreeViewModel::follow()
{
    auto& s = *state_;
    if (!s.active) return;
    const auto* position = s.board.position();
    const chesscore::PositionQuery next{position ? position->fen.toStdString() : std::string{}, s.board.chess960()};
    if (next == s.query && (s.busy || s.tree)) return;
    s.tree.reset();
    s.query = next;
    if (s.indexing) return; // The completed index will search the newest Board position.
    s.task.cancel();
    s.delay.stop();
    s.busy = false;
    s.progress = 0;
    if (!s.sources || s.sources->empty()) s.message = tr("Open a database or import games into Clipbase.");
    else if (!position) s.message = tr("Open a game on the Board.");
    else if (const auto found = std::ranges::find(s.cache, next, &Entry::query); found != s.cache.end()) {
        s.tree = found->tree;
    } else {
        s.busy = true;
        s.message = s.index ? tr("Finding games…") : tr("Indexing positions…");
        s.delay.start();
    }
    emit changed();
}

void OpeningTreeViewModel::start()
{
    auto& s = *state_;
    s.indexing = !s.index;
    s.task.submit([this, sources = s.sources, index = s.index, query = s.query](std::stop_token stop) -> LatestTask::Completion {
        const auto progress = [this, stop, last = -1](std::uint64_t n, std::uint64_t total) mutable {
            const auto value = total ? static_cast<int>(n * 100 / total) : 100;
            if (value == last) return;
            last = value;
            QMetaObject::invokeMethod(this, [this, value, stop] {
                if (stop.stop_requested()) return;
                state_->progress = value;
                emit progressChanged();
            }, Qt::QueuedConnection);
        };
        if (!index) {
            auto built = chesscore::PositionIndex::build(*sources, stop, progress);
            if (!built) throw std::runtime_error(built.error());
            return [this, built = std::move(*built)] {
                state_->index = built;
                state_->indexing = state_->busy = false;
                follow();
            };
        }
        auto tree = chesscore::search_position(*sources, query, index.get(), stop, progress);
        if (!tree) throw std::runtime_error(tree.error());
        return [this, result = std::make_shared<const chesscore::OpeningTree>(std::move(*tree))] {
            auto& state = *state_;
            state.busy = false;
            state.tree = result;
            state.cache.push_front({state.query, result});
            std::size_t rows = 0;
            for (const auto& entry : state.cache) rows += entry.tree->matches.capacity();
            while (state.cache.size() > 8 || rows > 8 * 1024 * 1024) {
                rows -= state.cache.back().tree->matches.capacity();
                state.cache.pop_back();
            }
            emit changed();
        };
    }, [this](const QString& error) { fail(error); });
}

void OpeningTreeViewModel::fail(const QString& error)
{
    state_->busy = state_->indexing = false;
    state_->message = tr("Could not find games. %1").arg(error);
    emit changed();
}

bool OpeningTreeViewModel::canPlay(int row) const
{
    return ready() && !state_->board.saving() && row >= 0 && static_cast<std::size_t>(row) < state_->tree->moves.size()
        && state_->tree->moves[static_cast<std::size_t>(row)].uci != "0000";
}

void OpeningTreeViewModel::play(int row)
{
    if (!canPlay(row)) return;
    const auto uci = state_->tree->moves[static_cast<std::size_t>(row)].uci;
    const auto square = [&](int i) { return uci[i] - 'a' + (uci[i + 1] - '1') * 8; };
    state_->board.playMove(square(0), square(2), uci.size() == 5 ? uci[4] : char{});
}

void OpeningTreeViewModel::showGames()
{
    if (matches()) emit gamesRequested();
}

}
