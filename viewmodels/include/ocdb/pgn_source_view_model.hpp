#pragma once

#include <ocdb/game_preview_view_model.hpp>

#include <QObject>
#include <QStringList>
#include <QTextDocument>

#include <functional>
#include <memory>
#include <stop_token>

class QAbstractItemModel;

namespace ocdb {

class SessionStore;

// One PGN file edited as source. The text document is the only place where a game changes: the board, the tag
// table and the annotation commands make text edits in it, so its undo history covers them all.
class PgnSourceViewModel final : public QObject {
    Q_OBJECT

public:
    enum class Job { none, opening, indexing, checking, saving, changing };
    enum class Values { player, event, site, date, round, eco };
    using MoveResult = GamePreviewViewModel::MoveResult;

    // The store receives a copy of the unsaved edits.
    explicit PgnSourceViewModel(QObject* parent = nullptr, SessionStore* session = nullptr);
    ~PgnSourceViewModel() override;

    [[nodiscard]] QString path() const;
    [[nodiscard]] bool isOpen() const { return !path().isEmpty(); }
    [[nodiscard]] QString encoding() const;
    [[nodiscard]] quint32 gameCount() const;
    [[nodiscard]] quint32 modifiedGames() const;
    [[nodiscard]] bool modified() const { return modifiedGames() != 0; }

    [[nodiscard]] Job job() const;
    [[nodiscard]] bool busy() const { return job() != Job::none; }
    [[nodiscard]] int permille() const; // -1 while the length is unknown.
    [[nodiscard]] QString jobText() const;

    // Discards the open file. Ask before calling it when there are unsaved edits.
    void open(const QString& path);
    void closeFile(); // Also discards edits.
    void save(const QString& destination = {});
    void check();
    void cancel();
    // Opens the file of an earlier session with its unsaved edits. When they do not fit the file any more, the edited
    // games go to a new file, which opens instead.
    void restoreUnsaved(const QByteArray& edits);
    [[nodiscard]] bool restoring() const;

    [[nodiscard]] QAbstractItemModel* games() const;
    [[nodiscard]] bool listing() const;
    [[nodiscard]] QString listText() const;
    [[nodiscard]] QString valueFilter() const; // The value that the list is limited to.
    void setFilter(const QString& text);
    void setSort(int column, bool descending); // A negative column is the order in the file.
    void showValue(Values kind, const QString& value);
    void clearValueFilter();

    [[nodiscard]] QAbstractItemModel* problems() const;
    [[nodiscard]] QString checkText() const;
    void openProblem(int row);

    // -1 when no game is open.
    [[nodiscard]] qint64 currentGame() const;
    [[nodiscard]] int currentRow() const; // In the list, or -1.
    void openRow(int row);
    void openGame(quint32 game);
    [[nodiscard]] bool editable() const;
    [[nodiscard]] bool currentModified() const;
    [[nodiscard]] QTextDocument* document() const;
    void revertGame();
    void deleteGame();
    // Stores a pending edit. Call it before asking for modified().
    void commit();

    [[nodiscard]] const PreviewBoardPosition* position() const;
    [[nodiscard]] QString positionText() const;
    // Why the board does not show the place of the caret, or empty.
    [[nodiscard]] QString outOfDate() const;
    [[nodiscard]] QString problem() const;
    [[nodiscard]] int problemPosition() const; // In the document, or -1.
    void showProblem();
    void setCaret(int position);
    MoveResult playMove(int from, int to, char promotion = '\0');
    [[nodiscard]] bool canGoBack() const;
    [[nodiscard]] bool canGoForward() const;
    void first();
    void previous();
    void next();
    void last();

    [[nodiscard]] bool canAnnotate() const; // The moves are readable.
    [[nodiscard]] bool onMove() const;      // And the caret is at one.
    [[nodiscard]] QString comment() const;
    [[nodiscard]] QString setComment(const QString& text); // Returns an error, or nothing.
    [[nodiscard]] int symbol() const;
    void setSymbol(int nag);
    void deleteLine();

    [[nodiscard]] QAbstractItemModel* tags() const; // Name and value. Values are editable.
    [[nodiscard]] QString setTag(const QString& name, const QString& value);
    [[nodiscard]] bool canRemoveTag(int row) const;
    void removeTag(int row);

    [[nodiscard]] QAbstractItemModel* values() const; // Value and games.
    void setValuesActive(bool active);
    void setValues(Values kind, const QString& filter);
    [[nodiscard]] Values valuesKind() const;
    void changeValue(const QString& from, const QString& to);
    [[nodiscard]] bool canUndoChange() const;
    void undoChange();

    static constexpr int tagNameColumn = 0;
    static constexpr int tagValueColumn = 1;

signals:
    void changed();         // The file, the job, or what the commands can do.
    void listChanged();
    void gameChanged();     // The text, its tags or its problem.
    void positionChanged();
    void gameReplaced();    // Another game's text is in the document.
    void selectionRequested(int begin, int end);
    void message(const QString& text);
    void recovered(const QString& text); // The open file holds games that could not be restored in their own file.

private:
    struct State;
    std::unique_ptr<State> state_;

    void startJob(Job job, std::function<std::function<void()>(std::stop_token, const std::function<void(quint64, quint64)>&)> work);
    void resetGames();
    void startScan();
    void replayEdits();
    void recoverEdits();
    void clearCopy();
    void refreshList();
    void refreshValues();
    void loadGame(quint32 game);
    void schedule();
    void parse();
    void accept(std::shared_ptr<const void> parsed);
    void select(std::size_t move);
    [[nodiscard]] bool ready(); // The parsed game is that of the document.
    void apply(const void* change);
};

}
