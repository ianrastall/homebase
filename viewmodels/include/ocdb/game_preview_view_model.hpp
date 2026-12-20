#pragma once

#include <ocdb/stockfish_process.hpp>

#include <QByteArray>
#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace chesscore { struct GameSource; }

namespace ocdb {

struct PreviewBoardPosition {
    QByteArray pieces;
    QByteArray fen;
    bool whiteToMove = true;
    int from = -1;
    int to = -1;
};

struct BoardAnnotation {
    QString text;
    int nag = -1;
    bool before = false;
    bool lineComment = false;
};

struct BoardVariation {
    quint64 id;
    QString title;
};

// One move of the complete game in reading order. Variations follow the move they replace.
struct NotationMove {
    quint64 node = 0;
    int depth = 0;           // Zero for the main line.
    bool startsLine = false; // The first move of a variation, or a line that resumes after one.
    QString text;
    QString before; // Comments and symbols.
    QString after;
};

class GamePreviewViewModel final : public QObject {
    Q_OBJECT

public:
    enum class MoveResult { played, illegal, promotionRequired };
    explicit GamePreviewViewModel(QObject* parent = nullptr);
    ~GamePreviewViewModel() override;

    [[nodiscard]] const QString& title() const;
    [[nodiscard]] const QString& details() const;
    [[nodiscard]] const QString& status() const;
    [[nodiscard]] const QStringList& moves() const;
    [[nodiscard]] const PreviewBoardPosition* position() const;
    [[nodiscard]] int ply() const;
    [[nodiscard]] bool analyzing() const;
    [[nodiscard]] bool chess960() const;
    MoveResult playMove(int from, int to, char promotion = '\0');

    void load(const chesscore::GameSource& source, quint64 game, const std::string& positionKey = {});
    void loadEditor(const chesscore::GameSource& source, quint64 game, const std::string& positionKey = {});
    void goToMainLinePosition(const std::string& positionKey);
    // The unsaved changes of the Board, for a session store. Empty when there are none.
    [[nodiscard]] QByteArray unsavedState() const;
    void restoreUnsaved(const QByteArray& state);
    [[nodiscard]] bool restoring() const;
    [[nodiscard]] bool isEditing(const chesscore::GameSource& source, quint64 game) const;
    [[nodiscard]] bool editorReady() const;
    [[nodiscard]] bool modified() const;
    [[nodiscard]] bool saving() const;
    [[nodiscard]] bool canUndo() const;
    [[nodiscard]] bool canRedo() const;
    [[nodiscard]] bool canPromote() const;
    [[nodiscard]] bool canDemote() const;
    [[nodiscard]] QStringList continuations() const;
    [[nodiscard]] int currentContinuation() const;
    [[nodiscard]] int continuationCount(int ply) const;
    [[nodiscard]] QList<BoardAnnotation> annotations() const;
    [[nodiscard]] QString notationAnnotations(int ply, bool before) const;
    [[nodiscard]] QString notationSymbols(int ply) const;
    [[nodiscard]] static QString nagLabel(int nag);

    // The complete game, read in parts so that a view never builds all of a large tree.
    [[nodiscard]] int notationSize() const;
    [[nodiscard]] int notationIndex() const;
    [[nodiscard]] QList<NotationMove> notationMoves(int first, int count) const;

    [[nodiscard]] services::EnginePosition enginePosition() const;
    [[nodiscard]] services::EngineGame engineGame() const;
    [[nodiscard]] std::optional<services::EngineEvaluation> savedEvaluation() const;
    [[nodiscard]] quint64 editRevision() const;
    [[nodiscard]] bool hasMainLine() const;
    [[nodiscard]] quint64 explorerRevision() const;
    [[nodiscard]] QList<BoardVariation> sideVariations(quint64 line) const;
    [[nodiscard]] QList<quint64> activeVariationPath() const;
    void openVariation(quint64 line);
    enum class AnalysisResult { applied, unchanged, stale };
    AnalysisResult applyAnalysis(quint64 revision, const QList<services::EngineMark>& marks);

    bool setComment(int index, const QString& text);
    void setNag(int index, int nag);
    void removeAnnotation(int index);

public slots:
    void clear();
    void goToPly(int ply);
    void previous();
    void next();
    void first();
    void last();
    void returnToGame();
    void chooseContinuation(int index);
    void promoteVariation();
    void demoteVariation();
    void deleteLine();
    void undo();
    void redo();
    void save();

signals:
    void gameChanged();
    void positionChanged();
    void editorChanged();
    void saveStatus(const QString& message);
    void gameSaved(const QString& database);
    void restored(bool ok, const QByteArray& state);

private:
    struct State;
    std::unique_ptr<State> state_;
    void selectEditorNode(std::size_t id);
    void updateEditorPosition();
    void changeVariationOrder(std::size_t index);
    void changeAnnotation(int index, const BoardAnnotation* replacement);
    void pushEdit(const QString& label, std::function<void()> redo, std::function<void()> undo);
};

}
