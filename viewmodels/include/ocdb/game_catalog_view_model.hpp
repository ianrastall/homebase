#pragma once

#include <QObject>
#include <QString>

#include <memory>
#include <vector>

class QAbstractItemModel;
namespace chesscore { struct GameSource; }

namespace ocdb {

class GameCatalogViewModel final : public QObject {
    Q_OBJECT

public:
    enum class Section { Players, Tournaments };
    Q_ENUM(Section)

    explicit GameCatalogViewModel(QObject* parent = nullptr);
    ~GameCatalogViewModel() override;

    [[nodiscard]] QAbstractItemModel* model(Section section) const;
    [[nodiscard]] bool hasSources() const;
    [[nodiscard]] bool ready() const;
    [[nodiscard]] bool busy() const;
    [[nodiscard]] const QString& status() const;
    [[nodiscard]] const QString& query(Section section) const;
    [[nodiscard]] static QString formatDate(quint32 date);

    void setSources(std::shared_ptr<const std::vector<chesscore::GameSource>> sources, bool resetSearch);
    void setActive(bool active);
    void search(Section section, const QString& query);
    void showGames(Section section, int row);

public slots:
    void load();
    void cancel();

signals:
    void stateChanged();
    void searchesChanged();
    void scanProgress(quint64 scanned, quint64 total);
    void playerRequested(const QString& player);
    void tournamentRequested(const QString& name, const QString& site, quint32 edition);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}
