#pragma once

#include <QObject>
#include <QStringList>

#include <memory>
#include <vector>

namespace chesscore { struct GameSource; struct OpeningTree; struct PositionQuery; }

namespace ocdb {

class GamePreviewViewModel;

class OpeningTreeViewModel final : public QObject {
    Q_OBJECT

public:
    explicit OpeningTreeViewModel(GamePreviewViewModel& board);
    ~OpeningTreeViewModel() override;

    void setSources(std::shared_ptr<const std::vector<chesscore::GameSource>> sources, QString title);
    [[nodiscard]] QString source() const;
    [[nodiscard]] QString status() const;
    [[nodiscard]] bool busy() const;
    [[nodiscard]] int progress() const;
    [[nodiscard]] bool ready() const;
    [[nodiscard]] quint64 matches() const;
    [[nodiscard]] QList<QStringList> rows() const;
    [[nodiscard]] const chesscore::PositionQuery& query() const;
    [[nodiscard]] std::shared_ptr<const chesscore::OpeningTree> result() const;
    [[nodiscard]] bool canPlay(int row) const;

public slots:
    void setActive(bool active);
    void refresh();
    void cancel();
    void play(int row);
    void showGames();

signals:
    void changed();
    void progressChanged();
    void gamesRequested();

private:
    struct State;
    std::unique_ptr<State> state_;
    void follow();
    void start();
    void fail(const QString& error);
};

}
