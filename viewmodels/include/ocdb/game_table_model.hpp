#pragma once

#include <QAbstractTableModel>
#include <QStringList>

namespace ocdb {

class GameTableModel final : public QAbstractTableModel {
public:
    explicit GameTableModel(QStringList titles, QObject* parent = nullptr);
    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    void setPage(const QList<QStringList>& rows);

private:
    QStringList titles_;
    QList<QStringList> rows_;
};

}
