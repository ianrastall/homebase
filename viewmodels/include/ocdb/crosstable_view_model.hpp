#pragma once

#include <ocdb/listed_games.hpp>

#include <QObject>
#include <QStringList>

class QAbstractItemModel;

namespace ocdb {

class CrosstableViewModel final : public QObject {
    Q_OBJECT

public:
    // Automatic shows opponents for a round robin and rounds otherwise.
    enum class Layout { Automatic, Opponents, Rounds };

    explicit CrosstableViewModel(QObject* parent = nullptr);
    ~CrosstableViewModel() override;

    [[nodiscard]] QAbstractItemModel* model() const;
    [[nodiscard]] bool busy() const;
    [[nodiscard]] QString status() const;
    [[nodiscard]] Layout layout() const;
    void setLayout(Layout layout);

    // The first result column, the number of result columns, and the length of the longest result.
    struct ResultColumns {
        int first = 0;
        int count = 0;
        int characters = 0;
    };
    [[nodiscard]] ResultColumns resultColumns() const;

    // The table is built when it is active and its games have changed.
    void setGames(ListedGames games);
    void setActive(bool active);

    // The games behind a result, one description per game.
    [[nodiscard]] QStringList games(int row, int column) const;
    void openGame(int row, int column, int game);

    [[nodiscard]] QString tabSeparated() const;
    void exportCsv(const QString& path);

signals:
    void changed();
    void gameRequested(const chesscore::GameSource& source, quint64 game);

private:
    struct State;
    std::unique_ptr<State> state_;
    void load();
};

}
