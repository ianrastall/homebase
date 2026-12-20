#include "board_explorer.hpp"

#include <ocdb/game_preview_view_model.hpp>

#include <QAbstractItemModel>
#include <QHash>
#include <QTreeView>

namespace {

class Explorer final : public QAbstractItemModel {
public:
    Explorer(ocdb::GamePreviewViewModel& board, QObject* parent) : QAbstractItemModel(parent), board_(board) {}

    void sync()
    {
        if (revision_ == board_.explorerRevision()) return;
        beginResetModel();
        revision_ = board_.explorerRevision();
        children_.clear();
        locations_.clear();
        endResetModel();
    }

    int columnCount(const QModelIndex&) const override { return 1; }

    int rowCount(const QModelIndex& parent) const override
    {
        if (!parent.isValid()) return board_.editorReady() ? 1 : 0;
        return static_cast<int>(children(parent.internalId()).size());
    }

    QModelIndex index(int row, int column, const QModelIndex& parent) const override
    {
        if (column != 0 || !hasIndex(row, column, parent)) return {};
        return createIndex(row, 0, parent.isValid() ? static_cast<quintptr>(children(parent.internalId())[row].id) : quintptr{0});
    }

    QModelIndex parent(const QModelIndex& child) const override
    {
        if (!child.isValid() || child.internalId() == 0) return {};
        return indexFor(locations_.value(child.internalId()).parent);
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || role != Qt::DisplayRole) return {};
        if (index.internalId() == 0) return tr("Main line");
        const auto location = locations_.value(index.internalId());
        return children(location.parent)[location.row].title;
    }

    QModelIndex indexFor(quint64 id) const
    {
        if (id == 0) return index(0, 0, {});
        const auto found = locations_.constFind(id);
        return found == locations_.cend() ? QModelIndex{} : createIndex(found->row, 0, static_cast<quintptr>(id));
    }

private:
    struct Location { quint64 parent = 0; int row = 0; };

    const QList<ocdb::BoardVariation>& children(quint64 id) const
    {
        const auto existing = children_.constFind(id);
        if (existing != children_.cend()) return *existing;
        auto lines = board_.sideVariations(id);
        for (int row = 0; row < lines.size(); ++row) locations_.insert(lines[row].id, {id, row});
        return *children_.insert(id, std::move(lines));
    }

    ocdb::GamePreviewViewModel& board_;
    quint64 revision_ = 0;
    mutable QHash<quint64, QList<ocdb::BoardVariation>> children_;
    mutable QHash<quint64, Location> locations_;
};

}

QWidget* ocdb::ui::makeBoardExplorer(GamePreviewViewModel& board)
{
    auto* view = new QTreeView;
    view->setObjectName(QStringLiteral("boardExplorer"));
    view->setAccessibleName(QObject::tr("Game variations"));
    view->setHeaderHidden(true);
    view->setUniformRowHeights(true);
    view->setMinimumWidth(150);
    auto* explorer = new Explorer(board, view);
    view->setModel(explorer);
    const auto navigate = [&board](const QModelIndex& index) { if (index.isValid()) board.openVariation(index.internalId()); };
    QObject::connect(view, &QTreeView::clicked, view, navigate);
    QObject::connect(view, &QTreeView::activated, view, navigate);
    const auto follow = [view, explorer, &board] {
        explorer->sync();
        const auto path = board.activeVariationPath();
        QModelIndex current;
        for (const auto line : path) {
            current = explorer->indexFor(line);
            if (!current.isValid()) return;
            if (line != path.last() || line == 0) view->expand(current);
        }
        if (current.isValid() && current != view->currentIndex()) {
            view->setCurrentIndex(current);
            view->scrollTo(current);
        }
    };
    QObject::connect(&board, &GamePreviewViewModel::gameChanged, view, follow);
    QObject::connect(&board, &GamePreviewViewModel::positionChanged, view, follow);
    follow();
    return view;
}
