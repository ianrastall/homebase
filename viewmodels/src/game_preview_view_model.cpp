#include <ocdb/game_preview_view_model.hpp>

#include <chesscore/game_editor.hpp>
#include <chesscore/uci.hpp>

#include "latest_task.hpp"
#include "session_data.hpp"

#include <QUndoStack>

#include <algorithm>
#include <charconv>
#include <optional>
#include <stdexcept>
#include <vector>

namespace ocdb {
namespace {

struct Preview {
    QString title;
    QString details;
    QString status;
    QStringList moves;
    std::vector<PreviewBoardPosition> positions;
    bool chess960 = false;
};

std::optional<chesscore::MoveNode> mainLinePosition(const chesscore::GameEditor& editor, const std::string& key)
{
    if (key.empty()) return {};
    for (chesscore::MoveNode id = 0;;) {
        const auto& node = editor.node(id);
        if (node.position.fen.starts_with(key)) return id;
        if (node.children.empty()) return {};
        id = node.children.front();
    }
}

struct AnalysisLine {
    int fork = 0;
    QStringList moves;
    std::vector<PreviewBoardPosition> positions;
};

PreviewBoardPosition boardPosition(const chesscore::PreviewPosition& position)
{
    return {QByteArray(position.pieces.data(), static_cast<qsizetype>(position.pieces.size())),
        QByteArray::fromStdString(position.fen), position.white_to_move, position.from, position.to};
}

QString moveLabel(const chesscore::PreviewPosition& position)
{
    return QStringLiteral("%1%2 %3").arg(position.move_number).arg(position.white_to_move ? QStringLiteral("...")
        : QStringLiteral("."), QString::fromUtf8(position.san));
}

QString headerText(const std::string& text)
{
    // Avoid measuring arbitrary-length PGN tag values on the GUI thread.
    const auto value = QString::fromUtf8(text).simplified();
    return value.size() <= 160 ? value : value.left(159) + QChar(0x2026);
}

Preview describe(const chesscore::GameHeaders& headers, bool chess960)
{
    const auto white = headerText(headers.white);
    const auto black = headerText(headers.black);
    const auto unknown = GamePreviewViewModel::tr("Unknown player");
    Preview preview;
    preview.chess960 = chess960;
    preview.title = GamePreviewViewModel::tr("%1 – %2").arg(white.isEmpty() ? unknown : white, black.isEmpty() ? unknown : black);
    QStringList details{headerText(headers.event), headerText(headers.date), headerText(headers.result)};
    details.removeAll(QString{});
    preview.details = details.join(QStringLiteral(" · "));
    return preview;
}

class BoardEdit final : public QUndoCommand {
public:
    BoardEdit(const QString& label, std::function<void()> apply, std::function<void()> revert)
        : QUndoCommand(label), apply_(std::move(apply)), revert_(std::move(revert)) {}

    void redo() override { apply_(); }
    void undo() override { revert_(); }

private:
    std::function<void()> apply_;
    std::function<void()> revert_;
};

constexpr std::string_view engineMarker = " [%homebase_analysis ";

std::optional<int> generatedNag(std::string_view comment)
{
    if (!comment.starts_with("[%eval ") || !comment.ends_with(']')) return {};
    const auto marker = comment.find(engineMarker);
    if (marker == std::string_view::npos) return {};
    auto suffix = comment.substr(marker + engineMarker.size());
    suffix.remove_suffix(1);
    int value = 0;
    const auto result = std::from_chars(suffix.data(), suffix.data() + suffix.size(), value);
    if (result.ec != std::errc{} || result.ptr != suffix.data() + suffix.size() || (value != 0 && value != 2 && value != 4 && value != 6)) return {};
    return value;
}

QString annotationText(const std::string& text)
{
    if (generatedNag(text)) return QString::fromUtf8(text.substr(0, text.find(engineMarker)));
    return QString::fromUtf8(text);
}

}

namespace {

QString annotationLabels(const std::vector<chesscore::MoveAnnotation>& annotations)
{
    QStringList labels;
    for (const auto& item : annotations) {
        if (item.kind == chesscore::MoveAnnotation::Kind::nag) labels.append(GamePreviewViewModel::nagLabel(item.nag));
        else labels.append(QStringLiteral("{%1}").arg(annotationText(item.text.substr(0, 512)).simplified()));
        if (labels.size() == 8 && annotations.size() > 8) {
            labels.append(QStringLiteral("…"));
            break;
        }
    }
    return labels.join(u' ');
}

bool hasComment(const std::vector<chesscore::MoveAnnotation>& annotations)
{
    return std::ranges::any_of(annotations, [](const auto& item) { return item.kind != chesscore::MoveAnnotation::Kind::nag; });
}

struct NotationEntry {
    chesscore::MoveNode node;
    int depth;
    bool startsLine;
};

std::vector<NotationEntry> readingOrder(const chesscore::GameEditor& editor)
{
    // An explicit stack, because a line can be longer than the call stack allows.
    struct Step {
        chesscore::MoveNode node;
        int depth;
        bool startsLine;
        bool visited;
    };
    std::vector<NotationEntry> entries;
    std::vector<Step> steps{{0, 0, true, false}};
    while (!steps.empty()) {
        const auto step = steps.back();
        steps.pop_back();
        const auto& node = editor.node(step.node);
        if (step.visited) {
            if (!node.children.empty())
                steps.push_back({node.children.front(), step.depth, step.node == 0 || entries.back().node != step.node, false});
            continue;
        }
        entries.push_back({step.node, step.depth, step.startsLine});
        steps.push_back({step.node, step.depth, false, true});
        if (step.node == 0) continue;
        const auto& siblings = editor.node(node.parent).children;
        if (siblings.front() != step.node) continue;
        for (auto i = siblings.size(); --i > 0;) steps.push_back({siblings[i], step.depth + 1, true, false});
    }
    return entries;
}

}

struct GamePreviewViewModel::State {
    explicit State(GamePreviewViewModel& owner) : task(owner), saveTask(owner) {}

    Preview preview;
    std::optional<AnalysisLine> analysis;
    std::shared_ptr<chesscore::GameEditor> editor;
    std::optional<chesscore::GameSource> source;
    quint64 ordinal = 0;
    quint64 editRevision = 0;
    quint64 explorerRevision = 0;
    std::vector<chesscore::MoveNode> route;
    std::vector<NotationEntry> notation;
    std::vector<int> notationIndexes; // By node.
    quint64 notationRevision = 0;
    std::optional<PreviewBoardPosition> editorPosition;
    QUndoStack history;
    int ply = 0;
    int variationFork = -1;
    bool saving = false;
    QByteArray restoring; // While it loads.
    LatestTask task;
    LatestTask saveTask;

    chesscore::MoveNode currentNode() const { return route[static_cast<std::size_t>(ply)]; }

    const std::vector<NotationEntry>& readNotation()
    {
        if (notationRevision == explorerRevision) return notation;
        notationRevision = explorerRevision;
        notation = editor ? readingOrder(*editor) : std::vector<NotationEntry>{};
        notationIndexes.clear();
        for (std::size_t i = 0; i < notation.size(); ++i) {
            if (notation[i].node >= notationIndexes.size()) notationIndexes.resize(notation[i].node + 1, -1);
            notationIndexes[notation[i].node] = static_cast<int>(i);
        }
        return notation;
    }

    std::size_t variationIndex() const
    {
        if (currentNode() == 0) return 0;
        const auto& siblings = editor->node(editor->node(currentNode()).parent).children;
        return static_cast<std::size_t>(std::ranges::find(siblings, currentNode()) - siblings.begin());
    }

    const PreviewBoardPosition* positionAt(int index) const
    {
        if (analysis && index > analysis->fork) return &analysis->positions[static_cast<std::size_t>(index - analysis->fork - 1)];
        return preview.positions.empty() ? nullptr : &preview.positions[static_cast<std::size_t>(index)];
    }
};

GamePreviewViewModel::GamePreviewViewModel(QObject* parent) : QObject(parent), state_(std::make_unique<State>(*this))
{
    connect(&state_->history, &QUndoStack::indexChanged, this, [this] {
        ++state_->editRevision;
        emit editorChanged();
    });
    connect(&state_->history, &QUndoStack::cleanChanged, this, &GamePreviewViewModel::editorChanged);
}
GamePreviewViewModel::~GamePreviewViewModel() = default;

const QString& GamePreviewViewModel::title() const { return state_->preview.title; }
const QString& GamePreviewViewModel::details() const { return state_->preview.details; }
const QString& GamePreviewViewModel::status() const { return state_->preview.status; }
const QStringList& GamePreviewViewModel::moves() const { return state_->analysis ? state_->analysis->moves : state_->preview.moves; }
int GamePreviewViewModel::ply() const { return state_->ply; }
bool GamePreviewViewModel::analyzing() const { return state_->editor ? state_->variationFork >= 0 : state_->analysis.has_value(); }
bool GamePreviewViewModel::chess960() const { return state_->preview.chess960; }
bool GamePreviewViewModel::editorReady() const { return static_cast<bool>(state_->editor); }
bool GamePreviewViewModel::modified() const { return editorReady() && !state_->history.isClean(); }
bool GamePreviewViewModel::saving() const { return state_->saving; }
bool GamePreviewViewModel::canUndo() const { return editorReady() && !saving() && state_->history.canUndo(); }
bool GamePreviewViewModel::canRedo() const { return editorReady() && !saving() && state_->history.canRedo(); }

const PreviewBoardPosition* GamePreviewViewModel::position() const
{
    return state_->editor ? &state_->editorPosition.value() : state_->positionAt(state_->ply);
}

void GamePreviewViewModel::load(const chesscore::GameSource& source, quint64 game, const std::string& positionKey)
{
    state_->preview = {};
    state_->analysis.reset();
    state_->preview.status = tr("Loading game…");
    state_->ply = 0;
    emit gameChanged();
    state_->task.submit([this, source, game, positionKey](std::stop_token stop) -> LatestTask::Completion {
        const auto loaded = chesscore::read_game_preview(source, game, stop);
        if (!loaded) throw std::runtime_error(loaded.error());
        auto preview = describe(loaded->headers, loaded->chess960);
        if (loaded->truncated) preview.status = tr("Showing the first %1 plies").arg(chesscore::preview_plies);
        preview.positions.reserve(loaded->positions.size());
        preview.moves.reserve(static_cast<qsizetype>(loaded->positions.size()));
        int initialPly = -1;
        for (const auto& position : loaded->positions) {
            if (initialPly < 0 && !positionKey.empty() && position.fen.starts_with(positionKey)) {
                initialPly = static_cast<int>(preview.positions.size());
            }
            preview.positions.push_back(boardPosition(position));
            preview.moves.push_back(position.san.empty() ? tr("Starting position") : moveLabel(position));
        }
        return [this, preview = std::move(preview), initialPly]() mutable {
            state_->ply = std::max(0, initialPly);
            state_->preview = std::move(preview);
            emit gameChanged();
        };
    }, [this](QString error) {
        state_->preview.status = tr("Could not load the game. %1").arg(error);
        emit gameChanged();
    });
}

void GamePreviewViewModel::loadEditor(const chesscore::GameSource& source, quint64 game, const std::string& positionKey)
{
    if (saving() || isEditing(source, game)) return;
    clear();
    state_->source = source;
    state_->ordinal = game;
    state_->preview.status = tr("Loading game…");
    emit gameChanged();
    state_->task.submit([this, source, game, positionKey](std::stop_token stop) -> LatestTask::Completion {
        auto loaded = chesscore::open_game_editor(source, game, stop);
        if (!loaded) throw std::runtime_error(loaded.error());
        auto preview = describe((*loaded)->headers(), (*loaded)->chess960());
        const auto initial = mainLinePosition(**loaded, positionKey).value_or(0);
        return [this, editor = std::move(*loaded), preview = std::move(preview), initial]() mutable {
            state_->editor = std::move(editor);
            state_->preview = std::move(preview);
            ++state_->explorerRevision;
            selectEditorNode(initial);
        };
    }, [this](QString error) {
        state_->source.reset();
        state_->preview.status = tr("Could not load the game. %1").arg(error);
        emit gameChanged();
    });
}

QByteArray GamePreviewViewModel::unsavedState() const
{
    if (!modified() || saving()) return {};
    const auto game = state_->editor->unsaved();
    if (!game) return {};
    return session_data::encode(session_data::Board{title(), QString::fromStdWString(state_->source->path.wstring()),
        state_->source->games, state_->ordinal, QByteArray::fromStdString(game->original), QByteArray::fromStdString(game->edited)});
}

bool GamePreviewViewModel::restoring() const { return !state_->restoring.isEmpty(); }

void GamePreviewViewModel::restoreUnsaved(const QByteArray& bytes)
{
    const auto board = session_data::readBoard(bytes);
    if (!board || modified() || saving()) {
        emit restored(false, bytes);
        return;
    }
    clear();
    const chesscore::GameSource source{std::filesystem::path(board->database.toStdWString()), board->games};
    state_->source = source;
    state_->ordinal = board->ordinal;
    state_->preview.status = tr("Restoring unsaved changes…");
    state_->restoring = bytes;
    emit gameChanged();
    state_->task.submit([this, source, bytes, board = *board](std::stop_token stop) -> LatestTask::Completion {
        auto loaded = chesscore::restore_game_editor(source, board.ordinal, {board.original.toStdString(), board.edited.toStdString()}, stop);
        if (!loaded) throw std::runtime_error(loaded.error());
        auto preview = describe((*loaded)->headers(), (*loaded)->chess960());
        return [this, editor = std::move(*loaded), preview = std::move(preview)]() mutable {
            const auto bytes = std::exchange(state_->restoring, {});
            state_->editor = std::move(editor);
            state_->preview = std::move(preview);
            ++state_->explorerRevision;
            selectEditorNode(0);
            state_->history.resetClean(); // The views hear of the edits, so the position must be there.
            emit restored(true, bytes);
        };
    }, [this](const QString&) { clear(); });
}

void GamePreviewViewModel::goToMainLinePosition(const std::string& positionKey)
{
    if (!editorReady() || saving()) return;
    if (const auto id = mainLinePosition(*state_->editor, positionKey)) selectEditorNode(*id);
}

bool GamePreviewViewModel::isEditing(const chesscore::GameSource& source, quint64 game) const
{
    return state_->source == source && state_->ordinal == game;
}

void GamePreviewViewModel::clear()
{
    if (saving()) return;
    ++state_->editRevision;
    ++state_->explorerRevision;
    state_->task.cancel();
    state_->preview = {};
    state_->analysis.reset();
    state_->source.reset();
    state_->editor.reset();
    state_->editorPosition.reset();
    state_->route.clear();
    state_->variationFork = -1;
    state_->ply = 0;
    state_->history.clear();
    emit gameChanged();
    // Another game took its place, or it does not fit its database any more.
    if (const auto bytes = std::exchange(state_->restoring, {}); !bytes.isEmpty()) emit restored(false, bytes);
}

void GamePreviewViewModel::goToPly(int ply)
{
    if (ply < 0 || ply >= moves().size() || ply == state_->ply) return;
    state_->ply = ply;
    if (state_->editor) updateEditorPosition();
    emit positionChanged();
}

void GamePreviewViewModel::previous() { goToPly(ply() - 1); }
void GamePreviewViewModel::next() { goToPly(ply() + 1); }
void GamePreviewViewModel::first() { goToPly(0); }
void GamePreviewViewModel::last() { goToPly(static_cast<int>(moves().size()) - 1); }

GamePreviewViewModel::MoveResult GamePreviewViewModel::playMove(int from, int to, char promotion)
{
    if (auto& editor = state_->editor) {
        if (saving()) return MoveResult::illegal;
        const auto parent = state_->currentNode();
        const auto move = editor->prepare_move(parent, from, to, promotion);
        if (!move) return move.error() == chesscore::BoardMoveError::promotion_required ? MoveResult::promotionRequired : MoveResult::illegal;
        const auto id = move->node;
        if (move->existing) {
            if (ply() + 1 < moves().size() && state_->route[static_cast<std::size_t>(ply() + 1)] == id) next();
            else selectEditorNode(id);
        } else {
            const auto index = editor->node(parent).children.size();
            pushEdit(tr("Enter Move"), [this, id, index] { state_->editor->insert_move(id, index); ++state_->explorerRevision; selectEditorNode(id); },
                [this, id, parent] { state_->editor->remove_move(id); ++state_->explorerRevision; selectEditorNode(parent); });
        }
        return MoveResult::played;
    }
    const auto* current = position();
    if (!current || static_cast<std::size_t>(ply()) >= chesscore::preview_plies) return MoveResult::illegal;
    const auto next = chesscore::play_board_move(std::string_view(current->fen.constData(),
        static_cast<std::size_t>(current->fen.size())), state_->preview.chess960, from, to, promotion);
    if (!next) return next.error() == chesscore::BoardMoveError::promotion_required ? MoveResult::promotionRequired : MoveResult::illegal;
    auto board = boardPosition(*next);
    if (ply() + 1 < moves().size() && state_->positionAt(ply() + 1)->fen == board.fen) {
        goToPly(ply() + 1);
        return MoveResult::played;
    }
    if (!state_->analysis || ply() < state_->analysis->fork) {
        state_->analysis = AnalysisLine{ply(), state_->preview.moves.mid(0, ply() + 1), {}};
    }
    auto& analysis = *state_->analysis;
    analysis.positions.resize(static_cast<std::size_t>(ply() - analysis.fork));
    analysis.moves.resize(ply() + 1);
    analysis.positions.push_back(std::move(board));
    analysis.moves.push_back(moveLabel(*next));
    ++state_->ply;
    emit gameChanged();
    return MoveResult::played;
}

void GamePreviewViewModel::returnToGame()
{
    if (state_->editor) {
        if (state_->variationFork >= 0) selectEditorNode(state_->route[static_cast<std::size_t>(std::min(ply(), state_->variationFork))]);
        return;
    }
    if (!state_->analysis) return;
    if (ply() > state_->analysis->fork) state_->ply = state_->analysis->fork;
    state_->analysis.reset();
    emit gameChanged();
}

void GamePreviewViewModel::selectEditorNode(std::size_t id)
{
    const auto& editor = *state_->editor;
    auto& route = state_->route;
    route.clear();
    for (auto ancestor = id; ancestor != 0; ancestor = editor.node(ancestor).parent) route.push_back(ancestor);
    route.push_back(0);
    std::ranges::reverse(route);
    state_->ply = static_cast<int>(route.size()) - 1;
    for (auto current = id; !editor.node(current).children.empty();) {
        current = editor.node(current).children.front();
        route.push_back(current);
    }
    state_->variationFork = -1;
    auto& labels = state_->preview.moves;
    labels.clear();
    labels.reserve(static_cast<qsizetype>(route.size()));
    labels.append(tr("Starting position"));
    for (std::size_t i = 1; i < route.size(); ++i) {
        const auto& node = editor.node(route[i]);
        if (state_->variationFork < 0 && editor.node(node.parent).children.front() != route[i]) {
            state_->variationFork = static_cast<int>(i) - 1;
        }
        labels.append(moveLabel(node.position));
    }
    updateEditorPosition();
    emit gameChanged();
}

void GamePreviewViewModel::updateEditorPosition()
{
    state_->editorPosition = boardPosition(state_->editor->node(state_->currentNode()).position);
}

QStringList GamePreviewViewModel::continuations() const
{
    QStringList labels;
    if (const auto& editor = state_->editor) {
        for (const auto id : editor->node(state_->currentNode()).children) labels.append(moveLabel(editor->node(id).position));
    }
    return labels;
}

int GamePreviewViewModel::currentContinuation() const
{
    if (!editorReady() || ply() + 1 >= moves().size()) return -1;
    const auto& children = state_->editor->node(state_->currentNode()).children;
    const auto next = state_->route[static_cast<std::size_t>(ply() + 1)];
    return static_cast<int>(std::ranges::find(children, next) - children.begin());
}

int GamePreviewViewModel::continuationCount(int ply) const
{
    if (!editorReady() || ply < 0 || static_cast<std::size_t>(ply) >= state_->route.size()) return 0;
    return static_cast<int>(state_->editor->node(state_->route[static_cast<std::size_t>(ply)]).children.size());
}

void GamePreviewViewModel::chooseContinuation(int index)
{
    if (!editorReady() || index < 0) return;
    const auto& children = state_->editor->node(state_->currentNode()).children;
    if (static_cast<std::size_t>(index) < children.size()) selectEditorNode(children[static_cast<std::size_t>(index)]);
}

bool GamePreviewViewModel::canPromote() const
{
    return editorReady() && !saving() && state_->variationIndex() > 0;
}

bool GamePreviewViewModel::canDemote() const
{
    if (!editorReady() || saving() || state_->currentNode() == 0 || state_->variationIndex() != 0) return false;
    const auto parent = state_->editor->node(state_->currentNode()).parent;
    return state_->editor->node(parent).children.size() > 1;
}

void GamePreviewViewModel::changeVariationOrder(std::size_t index)
{
    const auto id = state_->currentNode();
    const auto previous = state_->variationIndex();
    const auto label = index == 0 ? tr("Promote Variation") : tr("Demote Main Line");
    pushEdit(label, [this, id, index] { state_->editor->reorder_move(id, index); ++state_->explorerRevision; selectEditorNode(id); },
        [this, id, previous] { state_->editor->reorder_move(id, previous); ++state_->explorerRevision; selectEditorNode(id); });
}

void GamePreviewViewModel::promoteVariation() { if (canPromote()) changeVariationOrder(0); }
void GamePreviewViewModel::demoteVariation() { if (canDemote()) changeVariationOrder(1); }

void GamePreviewViewModel::deleteLine()
{
    if (!editorReady() || saving() || state_->currentNode() == 0) return;
    const auto id = state_->currentNode();
    const auto parent = state_->editor->node(id).parent;
    const auto index = state_->variationIndex();
    pushEdit(tr("Delete Line from Here"), [this, id, parent] { state_->editor->remove_move(id); ++state_->explorerRevision; selectEditorNode(parent); },
        [this, id, index] { state_->editor->insert_move(id, index); ++state_->explorerRevision; selectEditorNode(id); });
}

void GamePreviewViewModel::pushEdit(const QString& label, std::function<void()> redo, std::function<void()> undo)
{
    state_->history.push(new BoardEdit(label, std::move(redo), std::move(undo)));
}

void GamePreviewViewModel::undo() { if (canUndo()) state_->history.undo(); }
void GamePreviewViewModel::redo() { if (canRedo()) state_->history.redo(); }

QString GamePreviewViewModel::nagLabel(int nag)
{
    switch (nag) {
    case 1: return QStringLiteral("!");
    case 2: return QStringLiteral("?");
    case 3: return QStringLiteral("!!");
    case 4: return QStringLiteral("??");
    case 5: return QStringLiteral("!?");
    case 6: return QStringLiteral("?!");
    case 10: return QStringLiteral("=");
    case 14: return QStringLiteral("⩲");
    case 15: return QStringLiteral("⩱");
    case 16: return QStringLiteral("±");
    case 17: return QStringLiteral("∓");
    default: return QStringLiteral("$%1").arg(nag);
    }
}

QList<BoardAnnotation> GamePreviewViewModel::annotations() const
{
    QList<BoardAnnotation> items;
    if (!editorReady()) return items;
    const auto& node = state_->editor->node(state_->currentNode());
    using Kind = chesscore::MoveAnnotation::Kind;
    const auto append = [&items](const auto& annotations, bool before) {
        for (const auto& item : annotations) {
            items.push_back({annotationText(item.text), item.kind == Kind::nag ? item.nag : -1, before, item.kind == Kind::line_comment});
        }
    };
    append(node.before, true);
    append(node.after, false);
    return items;
}

QString GamePreviewViewModel::notationAnnotations(int ply, bool before) const
{
    if (!editorReady() || ply < 0 || static_cast<std::size_t>(ply) >= state_->route.size()) return {};
    const auto& node = state_->editor->node(state_->route[static_cast<std::size_t>(ply)]);
    return annotationLabels(before ? node.before : node.after);
}

QString GamePreviewViewModel::notationSymbols(int ply) const
{
    if (!editorReady() || ply < 0 || static_cast<std::size_t>(ply) >= state_->route.size()) return {};
    QString symbols;
    for (const auto& item : state_->editor->node(state_->route[static_cast<std::size_t>(ply)]).after)
        if (item.kind == chesscore::MoveAnnotation::Kind::nag) symbols += nagLabel(item.nag);
    return symbols;
}

int GamePreviewViewModel::notationSize() const { return static_cast<int>(state_->readNotation().size()); }

int GamePreviewViewModel::notationIndex() const
{
    if (!editorReady()) return -1;
    state_->readNotation();
    return state_->notationIndexes[state_->currentNode()];
}

QList<NotationMove> GamePreviewViewModel::notationMoves(int first, int count) const
{
    QList<NotationMove> moves;
    const auto& entries = state_->readNotation();
    const auto last = std::min(static_cast<int>(entries.size()), first + count);
    for (int i = std::max(0, first); i < last; ++i) {
        const auto& entry = entries[static_cast<std::size_t>(i)];
        const auto& node = state_->editor->node(entry.node);
        NotationMove move{entry.node, entry.depth, entry.startsLine, tr("Starting position"), annotationLabels(node.before), annotationLabels(node.after)};
        if (entry.node != 0) {
            // Black's move repeats its number after anything that interrupts the line.
            const bool numbered = !node.position.white_to_move || entry.startsLine || i == first || hasComment(node.before) ||
                hasComment(state_->editor->node(node.parent).after);
            move.text = numbered ? moveLabel(node.position) : QString::fromUtf8(node.position.san);
        }
        moves.append(std::move(move));
    }
    return moves;
}

bool GamePreviewViewModel::setComment(int index, const QString& text)
{
    if (!editorReady() || saving()) return false;
    const auto items = annotations();
    if (index >= items.size() || index < -1) return false;
    const auto current = index < 0 ? BoardAnnotation{} : items[index];
    if (current.nag >= 0 || text.contains(QChar::Null) || text.contains(u'\r') ||
        (current.lineComment ? text.contains(u'\n') : text.contains(u'}'))) return false;
    const BoardAnnotation replacement{text, -1, current.before, current.lineComment};
    changeAnnotation(index, &replacement);
    return true;
}

void GamePreviewViewModel::setNag(int index, int nag)
{
    if (!editorReady() || saving() || nag < 0 || nag > 65535 || (state_->currentNode() == 0 && index < 0)) return;
    const auto items = annotations();
    if (index < -1 || index >= items.size() || (index >= 0 && items[index].nag < 0)) return;
    const BoardAnnotation replacement{{}, nag, index >= 0 && items[index].before, false};
    changeAnnotation(index, &replacement);
}

void GamePreviewViewModel::removeAnnotation(int index)
{
    if (index >= 0) changeAnnotation(index, nullptr);
}

void GamePreviewViewModel::changeAnnotation(int index, const BoardAnnotation* replacement)
{
    if (!editorReady() || saving()) return;
    using Kind = chesscore::MoveAnnotation::Kind;
    const auto id = state_->currentNode();
    const auto& node = state_->editor->node(id);
    const auto leading = static_cast<int>(node.before.size());
    if (index >= leading + static_cast<int>(node.after.size())) return;
    auto before = node.before;
    auto after = node.after;
    auto& destination = index >= 0 && index < leading ? before : after;
    if (index < 0 || replacement) {
        const auto kind = replacement->nag >= 0 ? Kind::nag : replacement->lineComment ? Kind::line_comment : Kind::comment;
        chesscore::MoveAnnotation item{kind, replacement->text.toStdString(), static_cast<std::uint16_t>(std::max(0, replacement->nag))};
        if (index < 0) {
            if (kind == Kind::nag && std::ranges::find(destination, item) != destination.end()) return;
            destination.push_back(std::move(item));
        } else {
            auto& current = destination[static_cast<std::size_t>(index < leading ? index : index - leading)];
            if (current == item) return;
            current = std::move(item);
        }
    } else {
        destination.erase(destination.begin() + (index < leading ? index : index - leading));
    }
    const auto apply = [this, id](const auto& leadingItems, const auto& items) {
        state_->editor->set_annotations(id, leadingItems, items);
        if (id != state_->currentNode()) selectEditorNode(id);
        else emit gameChanged();
    };
    pushEdit(tr("Edit Annotation"), [apply, before = std::move(before), after = std::move(after)] { apply(before, after); },
        [apply, before = node.before, after = node.after] { apply(before, after); });
}

void GamePreviewViewModel::save()
{
    if (!modified() || saving()) return;
    state_->saving = true;
    emit editorChanged();
    emit saveStatus(tr("Saving game…"));
    const auto database = QString::fromStdWString(state_->source->path.wstring());
    state_->saveTask.submit([this, editor = state_->editor, database](std::stop_token stop) -> LatestTask::Completion {
        const auto result = editor->save(stop);
        if (!result) throw std::runtime_error(result.error());
        return [this, database] {
            state_->saving = false;
            state_->history.setClean();
            emit editorChanged();
            emit saveStatus(tr("Game saved."));
            emit gameSaved(database);
        };
    }, [this](QString error) {
        state_->saving = false;
        emit editorChanged();
        emit saveStatus(tr("Could not save the game. %1").arg(error));
    });
}

services::EnginePosition GamePreviewViewModel::enginePosition() const
{
    if (!editorReady()) return {};
    const auto& editor = *state_->editor;
    const auto& current = editor.node(state_->currentNode()).position;
    auto historyFen = QByteArray::fromStdString(editor.node(0).position.fen);
    QByteArray moves;
    for (int ply = 1; ply <= state_->ply; ++ply) {
        const auto& position = editor.node(state_->route[static_cast<std::size_t>(ply)]).position;
        if (position.uci == "0000") {
            historyFen = QByteArray::fromStdString(position.fen);
            moves.clear();
        } else {
            if (!moves.isEmpty()) moves += ' ';
            moves.append(position.uci.data(), static_cast<qsizetype>(position.uci.size()));
        }
    }
    return {QByteArray::fromStdString(current.fen), std::move(historyFen), std::move(moves), current.white_to_move, chess960()};
}

services::EngineGame GamePreviewViewModel::engineGame() const
{
    if (!editorReady()) return {};
    const auto& editor = *state_->editor;
    services::EngineGame game{{}, chess960()};
    for (chesscore::MoveNode id = 0; ; ) {
        const auto& node = editor.node(id);
        game.positions.append({QByteArray::fromStdString(node.position.fen), QByteArray::fromStdString(node.position.uci), node.position.white_to_move});
        if (node.children.empty()) break;
        id = node.children.front();
    }
    return game;
}

quint64 GamePreviewViewModel::editRevision() const { return state_->editRevision; }

bool GamePreviewViewModel::hasMainLine() const
{
    return editorReady() && !state_->editor->node(0).children.empty();
}

quint64 GamePreviewViewModel::explorerRevision() const { return state_->explorerRevision; }

QList<BoardVariation> GamePreviewViewModel::sideVariations(quint64 line) const
{
    QList<BoardVariation> variations;
    if (!editorReady()) return variations;
    const auto& editor = *state_->editor;
    for (auto id = static_cast<chesscore::MoveNode>(line); ;) {
        const auto& children = editor.node(id).children;
        if (children.empty()) break;
        for (std::size_t i = 1; i < children.size(); ++i) {
            const auto child = children[i];
            variations.append({child, moveLabel(editor.node(child).position)});
        }
        id = children.front();
    }
    return variations;
}

QList<quint64> GamePreviewViewModel::activeVariationPath() const
{
    if (!editorReady()) return {};
    const auto& editor = *state_->editor;
    QList<quint64> path;
    for (auto id = state_->currentNode(); id != 0; ) {
        const auto parent = editor.node(id).parent;
        if (id != editor.node(parent).children.front()) path.append(id);
        id = parent;
    }
    path.append(0);
    std::ranges::reverse(path);
    return path;
}

void GamePreviewViewModel::openVariation(quint64 line)
{
    if (editorReady()) selectEditorNode(static_cast<chesscore::MoveNode>(line));
}

std::optional<services::EngineEvaluation> GamePreviewViewModel::savedEvaluation() const
{
    if (!editorReady()) return {};
    const auto& annotations = state_->editor->node(state_->currentNode()).after;
    std::optional<chesscore::EngineScore> observed;
    for (const auto& item : annotations) {
        if (!item.text.contains("[%eval ")) continue;
        const auto score = chesscore::read_evaluation(item.text);
        if (!score) continue;
        observed = score;
        if (generatedNag(item.text)) break;
    }
    if (!observed) return {};
    return services::EngineEvaluation{QString::fromStdString(chesscore::evaluation_text(*observed)), chesscore::white_evaluation_share(*observed)};
}

GamePreviewViewModel::AnalysisResult GamePreviewViewModel::applyAnalysis(quint64 revision, const QList<services::EngineMark>& marks)
{
    if (revision != editRevision() || saving() || !hasMainLine()) return AnalysisResult::stale;
    using Annotation = chesscore::MoveAnnotation;
    struct Change {
        chesscore::MoveNode node;
        std::vector<Annotation> previous;
        std::vector<Annotation> updated;
    };
    std::vector<Change> changes;
    auto& editor = *state_->editor;
    chesscore::MoveNode id = 0;
    for (qsizetype index = 0; index < marks.size(); ++index) {
        const auto& node = editor.node(id);
        const auto& mark = marks[index];
        std::vector<Annotation> updated;
        for (std::size_t item = 0; item < node.after.size(); ++item) {
            const auto& existing = node.after[item];
            if (existing.kind == Annotation::Kind::comment) {
                if (const auto nag = generatedNag(existing.text)) {
                    if (*nag > 0 && item + 1 < node.after.size() && node.after[item + 1].kind == Annotation::Kind::nag &&
                        node.after[item + 1].nag == *nag) ++item;
                    continue;
                }
            }
            updated.push_back(existing);
        }
        const bool hasManualQuality = std::ranges::any_of(updated, [](const auto& annotation) {
            return annotation.kind == Annotation::Kind::nag && annotation.nag >= 1 && annotation.nag <= 6;
        });
        const int nag = hasManualQuality ? 0 : mark.nag;
        const auto score = mark.score.startsWith(u'+') ? mark.score.mid(1) : mark.score;
        const auto evaluation = QStringLiteral("[%eval %1,%2] [%homebase_analysis %3]").arg(score).arg(mark.depth).arg(nag);
        updated.push_back({Annotation::Kind::comment, evaluation.toStdString()});
        if (nag > 0) updated.push_back({Annotation::Kind::nag, {}, static_cast<std::uint16_t>(nag)});
        if (updated != node.after) changes.push_back({id, node.after, std::move(updated)});
        const bool final = index + 1 == marks.size();
        if (final != node.children.empty()) return AnalysisResult::stale;
        if (!final) id = node.children.front();
    }
    if (changes.empty()) return AnalysisResult::unchanged;
    const auto edits = std::make_shared<const std::vector<Change>>(std::move(changes));
    const auto apply = [this, edits](bool undo) {
        auto& game = *state_->editor;
        for (const auto& edit : *edits) game.set_annotations(edit.node, game.node(edit.node).before, undo ? edit.previous : edit.updated);
        emit gameChanged();
    };
    pushEdit(tr("Analyze Game"), [apply] { apply(false); }, [apply] { apply(true); });
    return AnalysisResult::applied;
}

}
