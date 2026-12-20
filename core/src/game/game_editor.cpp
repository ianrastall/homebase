#include <chesscore/game_editor.hpp>

#include "board_position.hpp"
#include "db/game_record.hpp"
#include "db/storage.hpp"

#include <algorithm>
#include <stdexcept>

namespace chesscore {
namespace {

using namespace detail;
using AnnotationKind = MoveAnnotation::Kind;

MoveAnnotation annotation_from_event(Event&& event)
{
    switch (event.kind) {
    case EventKind::comment: return {AnnotationKind::comment, std::move(event.text)};
    case EventKind::line_comment: return {AnnotationKind::line_comment, std::move(event.text)};
    case EventKind::nag: return {AnnotationKind::nag, {}, event.value};
    default: throw std::runtime_error("unexpected game annotation");
    }
}

Event annotation_event(const MoveAnnotation& annotation)
{
    switch (annotation.kind) {
    case AnnotationKind::comment:
        if (annotation.text.contains('}')) throw std::runtime_error("a PGN comment cannot contain a closing brace");
        return {EventKind::comment, 0, 0, annotation.text};
    case AnnotationKind::line_comment:
        if (annotation.text.find_first_of("\r\n") != std::string::npos) throw std::runtime_error("a PGN line comment cannot span lines");
        return {EventKind::line_comment, 0, 0, annotation.text};
    case AnnotationKind::nag: return {EventKind::nag, annotation.nag, 0, {}};
    }
    throw std::runtime_error("invalid annotation kind");
}

}

struct GameEditor::Data {
    struct Node {
        EditorNode view;
        std::uint16_t code;
    };

    GameSource source;
    std::uint64_t ordinal = 0;
    std::string original;
    Tags tags;
    GameHeaders headers;
    std::vector<Node> nodes;
    std::vector<Event> epilogue;
    Result result = Result::unfinished;
    std::size_t saved_main_length = 0;
    bool chess960 = false;

    void load(std::string_view record, std::stop_token stop);

    [[nodiscard]] std::size_t main_length() const
    {
        std::size_t length = 0;
        for (MoveNode id = 0; !nodes[id].view.children.empty(); id = nodes[id].view.children.front()) ++length;
        return length;
    }

    void write_line(Game& game, MoveNode id, bool write_siblings, std::size_t depth, std::stop_token stop) const
    {
        // Only a side line uses recursion. The moves along each line are written iteratively.
        if (depth > max_variation_depth) throw std::runtime_error("variation exceeds the nesting limit");
        while (true) {
            if (stop.stop_requested()) throw std::runtime_error("game save cancelled");
            if (game.events.size() >= max_game_events) throw std::runtime_error("game exceeds the event limit");
            const auto& [move, code] = nodes[id];
            if (!write_siblings) {
                for (const auto& item : move.before) game.events.push_back(annotation_event(item));
            }
            game.events.push_back({EventKind::move, code, {}});
            if (write_siblings) {
                // After promotion a former branch introduction belongs to the promoted move.
                for (const auto& item : move.before) game.events.push_back(annotation_event(item));
            }
            for (const auto& item : move.after) game.events.push_back(annotation_event(item));
            if (write_siblings) {
                const auto& siblings = nodes[move.parent].view.children;
                for (std::size_t i = 1; i < siblings.size(); ++i) {
                    game.events.push_back({EventKind::branch, 0, {}});
                    write_line(game, siblings[i], false, depth + 1, stop);
                    game.events.push_back({EventKind::end_branch, 0, {}});
                }
            }
            if (move.children.empty()) return;
            id = move.children.front();
            write_siblings = true;
        }
    }

    [[nodiscard]] Game build(std::stop_token stop) const
    {
        Game game;
        game.tags = tags;
        game.result = result;
        const auto length = main_length();
        if (length != saved_main_length) {
            for (auto& [name, value] : game.tags) {
                if (name == "PlyCount") value = std::to_string(length);
            }
        }
        const auto& root = nodes.front().view;
        for (const auto& item : root.after) game.events.push_back(annotation_event(item));
        if (!root.children.empty()) write_line(game, root.children.front(), true, 0, stop);
        game.result_index = static_cast<std::uint32_t>(game.events.size());
        game.events.insert(game.events.end(), epilogue.begin(), epilogue.end());
        if (game.events.size() > max_game_events) throw std::runtime_error("game exceeds the event limit");
        return game;
    }
};

GameEditor::GameEditor(std::unique_ptr<Data> data) : data_(std::move(data)) {}
GameEditor::~GameEditor() = default;

const GameHeaders& GameEditor::headers() const { return data_->headers; }
bool GameEditor::chess960() const { return data_->chess960; }
const EditorNode& GameEditor::node(MoveNode id) const { return data_->nodes.at(id).view; }

std::expected<GameEditor::PreparedMove, BoardMoveError> GameEditor::prepare_move(
    MoveNode parent, int from, int to, char promotion)
{
    const auto& current = node(parent);
    auto move = board_move(current.position.fen, chess960(), from, to, promotion);
    if (!move) return std::unexpected(move.error());
    for (const auto child : current.children) {
        if (data_->nodes[child].code == move->code) return PreparedMove{child, true};
    }
    const auto id = data_->nodes.size();
    if (id > max_game_events) return std::unexpected(BoardMoveError::illegal);
    data_->nodes.push_back({{std::move(move->position), parent, {}, {}, {}}, move->code});
    return PreparedMove{id, false};
}

void GameEditor::insert_move(MoveNode id, std::size_t index)
{
    auto& children = data_->nodes[node(id).parent].view.children;
    children.insert(children.begin() + static_cast<std::ptrdiff_t>(index), id);
}

void GameEditor::remove_move(MoveNode id)
{
    auto& children = data_->nodes[node(id).parent].view.children;
    std::erase(children, id);
}

void GameEditor::reorder_move(MoveNode id, std::size_t index)
{
    auto& children = data_->nodes[node(id).parent].view.children;
    const auto current = std::ranges::find(children, id);
    const auto target = children.begin() + static_cast<std::ptrdiff_t>(index);
    if (target < current) std::rotate(target, current, current + 1);
    if (target > current) std::rotate(current, current + 1, target + 1);
}

void GameEditor::set_annotations(MoveNode id, std::vector<MoveAnnotation> before, std::vector<MoveAnnotation> after)
{
    auto& node = data_->nodes.at(id).view;
    node.before = std::move(before);
    node.after = std::move(after);
}

void GameEditor::Data::load(std::string_view record, std::stop_token stop)
{
    auto game = decode_game_record(record);
    chess960 = is_chess960(normalized_variant(tag(game.tags, "Variant")));
    headers = {std::string(tag(game.tags, "White")), std::string(tag(game.tags, "Black")),
        std::string(result_text(game.result)), std::string(tag(game.tags, "Event")), std::string(tag(game.tags, "Date"))};
    result = game.result;
    tags = std::move(game.tags);
    Replay replay(tags);
    nodes.push_back({{preview_position(replay.board()), 0, {}, {}, {}}, 0});
    struct Branch {
        MoveNode anchor;
        bool started = false;
        std::vector<MoveAnnotation> prefix;
    };
    std::vector<Branch> branches;
    MoveNode current = 0;
    for (std::uint32_t i = 0; i < game.result_index; ++i) {
        if ((i & 255) == 0 && stop.stop_requested()) throw std::runtime_error("game load cancelled");
        auto& event = game.events[i];
        switch (event.kind) {
        case EventKind::move: {
            const auto move = replay.decode_move(event.value);
            if (!replay.legal(move)) throw std::runtime_error("illegal move in binary game");
            const auto id = nodes.size();
            EditorNode node{advance_preview(replay, move), current, {}, {}, {}};
            if (!branches.empty() && !branches.back().started) {
                node.before = std::move(branches.back().prefix);
                branches.back().started = true;
            }
            nodes[current].view.children.push_back(id);
            nodes.push_back({std::move(node), event.value});
            current = id;
            break;
        }
        case EventKind::branch:
            replay.branch();
            branches.push_back({current, false, {}});
            current = nodes[current].view.parent;
            break;
        case EventKind::end_branch:
            replay.end_branch();
            current = branches.back().anchor;
            branches.pop_back();
            break;
        default: {
            auto& destination = !branches.empty() && !branches.back().started
                ? branches.back().prefix : nodes[current].view.after;
            destination.push_back(annotation_from_event(std::move(event)));
            break;
        }
        }
    }
    if (!branches.empty()) throw std::runtime_error("unclosed variation in binary game");
    epilogue.assign(std::make_move_iterator(game.events.begin() + game.result_index), std::make_move_iterator(game.events.end()));
    saved_main_length = main_length();
}

std::expected<std::shared_ptr<GameEditor>, std::string> open_game_editor(
    const GameSource& source, std::uint64_t ordinal, std::stop_token stop)
{
    try {
        if (stop.stop_requested()) throw std::runtime_error("game load cancelled");
        auto data = std::make_unique<GameEditor::Data>();
        data->source = source;
        data->ordinal = ordinal;
        data->original = read_game_record(source, ordinal);
        data->load(data->original, stop);
        return std::shared_ptr<GameEditor>(new GameEditor(std::move(data)));
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<std::shared_ptr<GameEditor>, std::string> restore_game_editor(
    const GameSource& source, std::uint64_t ordinal, const UnsavedGame& game, std::stop_token stop)
{
    try {
        if (read_game_record(source, ordinal) != game.original) throw std::runtime_error("the game has changed in the database");
        auto data = std::make_unique<GameEditor::Data>();
        data->source = source;
        data->ordinal = ordinal;
        data->original = game.original;
        data->load(game.edited, stop);
        return std::shared_ptr<GameEditor>(new GameEditor(std::move(data)));
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<void, std::string> store_unsaved_game(const UnsavedGame& game, const std::filesystem::path& destination)
{
    try {
        GameEditor::Data{}.load(game.edited, {}); // Throws when it is not a complete game.
        DatabaseWriter output(destination, Durability::cached);
        const std::uint64_t size = game.edited.size();
        output.append(game.edited, std::span(&size, 1));
        (void)output.finish();
        return {};
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<void, std::string> GameEditor::save(std::stop_token stop)
{
    try {
        auto game = data_->build(stop);
        auto replacement = encode_game_record(game);
        replace_game_record(data_->source, data_->ordinal, data_->original, replacement, stop);
        data_->original = std::move(replacement);
        data_->tags = std::move(game.tags);
        data_->saved_main_length = data_->main_length();
        return {};
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<UnsavedGame, std::string> GameEditor::unsaved() const
{
    try {
        return UnsavedGame{data_->original, encode_game_record(data_->build({}))};
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

}
