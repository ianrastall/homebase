#pragma once

#include <QObject>
#include <QString>

#include <cstdint>
#include <memory>
#include <vector>

class QAbstractItemModel;
namespace chesscore { struct GameSource; }

namespace ocdb {

struct RatingOptions {
    double average = 2500;
    QString anchor;        // This player gets the rating above. Empty sets the pool average instead.
    int simulations = 0;   // Zero leaves out the error margins.
    int minimumGames = 1;  // Players with fewer games are left out of the calculation.
};

struct RatingSource {
    std::shared_ptr<const std::vector<chesscore::GameSource>> sources;
    std::shared_ptr<const std::vector<std::uint32_t>> selection; // Null for every game.
    QString title;
};

class RatingsViewModel final : public QObject {
    Q_OBJECT

public:
    enum Column { Rank, Player, Rating, Error, Games, Score, Wins, Draws, Losses, ColumnCount };

    explicit RatingsViewModel(QObject* parent = nullptr, const QString& executable = {});
    ~RatingsViewModel() override;

    // Sorts the last result.
    [[nodiscard]] QAbstractItemModel* model() const;
    [[nodiscard]] QString executable() const;
    void setExecutable(const QString& path);
    [[nodiscard]] bool busy() const;
    [[nodiscard]] QString status() const;

    void calculate(RatingSource source, const RatingOptions& options);
    // Keeps ratings that are already shown.
    void stop();
    // Ends the calculation and removes the result, for a change of database.
    void clear();
    void requestGames(int row);
    void exportCsv(const QString& path);

signals:
    void changed();
    void playerRequested(const QString& player);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}
