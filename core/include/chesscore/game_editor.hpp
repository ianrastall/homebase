#pragma once

#include <chesscore/game_preview.hpp>

#include <memory>

namespace chesscore {

using MoveNode = std::size_t;

struct MoveAnnotation {
    enum class Kind { comment, line_comment, nag };
    Kind kind;
    std::string text;
    std::uint16_t nag = 0;

    bool operator==(const MoveAnnotation&) const = default;
};

struct EditorNode {
    PreviewPosition position;
    MoveNode parent;
    std::vector<MoveNode> children;
    std::vector<MoveAnnotation> before;
    std::vector<MoveAnnotation> after;
};

// Changes that have not been saved, in the form that databases store.
struct UnsavedGame {
    std::string original; // As the game was when it was opened.
    std::string edited;
};

class GameEditor {
public:
    ~GameEditor();

    [[nodiscard]] const GameHeaders& headers() const;
    [[nodiscard]] bool chess960() const;
    [[nodiscard]] const EditorNode& node(MoveNode id) const;

    struct PreparedMove {
        MoveNode node;
        bool existing;
    };

    // New nodes stay detached until inserted. IDs survive detaching and reordering.
    [[nodiscard]] std::expected<PreparedMove, BoardMoveError> prepare_move(MoveNode parent, int from, int to, char promotion);
    void insert_move(MoveNode id, std::size_t index);
    void remove_move(MoveNode id);
    void reorder_move(MoveNode id, std::size_t index);
    void set_annotations(MoveNode id, std::vector<MoveAnnotation> before, std::vector<MoveAnnotation> after);

    [[nodiscard]] std::expected<void, std::string> save(std::stop_token stop = {});
    [[nodiscard]] std::expected<UnsavedGame, std::string> unsaved() const;

private:
    struct Data;
    explicit GameEditor(std::unique_ptr<Data> data);
    std::unique_ptr<Data> data_;

    friend std::expected<std::shared_ptr<GameEditor>, std::string> open_game_editor(const GameSource&, std::uint64_t, std::stop_token);
    friend std::expected<std::shared_ptr<GameEditor>, std::string> restore_game_editor(const GameSource&, std::uint64_t, const UnsavedGame&, std::stop_token);
    friend std::expected<void, std::string> store_unsaved_game(const UnsavedGame&, const std::filesystem::path&);
};

[[nodiscard]] std::expected<std::shared_ptr<GameEditor>, std::string> open_game_editor(
    const GameSource& source, std::uint64_t ordinal, std::stop_token stop = {});

// Opens a game with changes that were not saved. Fails when the database no longer holds the original.
[[nodiscard]] std::expected<std::shared_ptr<GameEditor>, std::string> restore_game_editor(
    const GameSource& source, std::uint64_t ordinal, const UnsavedGame& game, std::stop_token stop = {});

// Stores the edited game alone in a new session database.
[[nodiscard]] std::expected<void, std::string> store_unsaved_game(const UnsavedGame& game, const std::filesystem::path& destination);

}
