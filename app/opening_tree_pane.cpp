#include "opening_tree_pane.hpp"

#include <ocdb/opening_tree_view_model.hpp>

#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace ocdb::ui {
namespace {

class TreePane final : public QWidget {
public:
    TreePane(OpeningTreeViewModel& model, QMenu& menu) : model_(model)
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(12, 12, 12, 12);
        layout->setSpacing(8);
        auto* source = new QLabel(this);
        source->setTextFormat(Qt::PlainText);
        source->setWordWrap(true);
        source->setToolTip(tr("All games in the active database, including games hidden by table filters."));
        layout->addWidget(source);
        auto* status = new QLabel(this);
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        layout->addWidget(status);
        auto* progress = new QProgressBar(this);
        progress->setRange(0, 100);
        layout->addWidget(progress);

        auto* table = new QTableWidget(0, 7, this);
        table->setObjectName(QStringLiteral("openingTreeMoves"));
        table->setAccessibleName(tr("Main-line continuations"));
        table->setHorizontalHeaderLabels({tr("Move"), tr("Games"), tr("White %"), tr("1–0"), tr("½–½"), tr("0–1"), tr("*")});
        table->horizontalHeaderItem(2)->setToolTip(tr("White’s score in finished games. A draw counts as half a point."));
        table->horizontalHeaderItem(6)->setToolTip(tr("Unfinished games"));
        table->verticalHeader()->hide();
        auto* header = table->horizontalHeader();
        header->setMinimumSectionSize(fontMetrics().horizontalAdvance(QStringLiteral("9,999,999")) + 12);
        header->setSectionResizeMode(QHeaderView::Stretch);
        header->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        for (int col = 1; col < table->columnCount(); ++col) {
            table->horizontalHeaderItem(col)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        }
        table->setAlternatingRowColors(true);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        table->setToolTip(tr("Each game counts once, at its first visit. Double-click to play a move on the Board."));
        layout->addWidget(table, 1);

        auto* buttons = new QHBoxLayout;
        buttons->setSpacing(8);
        layout->addLayout(buttons);
        const auto command = [&](const QString& label, auto run) {
            auto* action = menu.addAction(label, this, run);
            auto* button = new QPushButton(label, this);
            buttons->addWidget(button);
            connect(button, &QPushButton::clicked, action, &QAction::trigger);
            connect(action, &QAction::enabledChanged, button, &QPushButton::setEnabled);
            return std::pair{action, button};
        };
        const auto [games, show] = command(tr("Show Games"), [this] { model_.showGames(); });
        games->setObjectName(QStringLiteral("showPositionGames"));
        show->setToolTip(tr("Show all games that reached this position in the Database window."));
        const auto [play, enter] = command(tr("Play Move"), [this, table] { model_.play(table->currentRow()); });
        play->setObjectName(QStringLiteral("playTreeMove"));
        enter->setToolTip(tr("Follow a recorded move or add an unsaved variation to the open game."));
        buttons->addStretch();
        const auto [refresh, retry] = command(tr("Refresh"), [this] { model_.refresh(); });
        const auto [cancel, stop] = command(tr("Cancel"), [this] { model_.cancel(); });
        menu.addSeparator();
        auto* copy = menu.addAction(tr("Copy Move Statistics"), this, [this, table] {
            QStringList headings;
            for (int col = 0; col < table->columnCount(); ++col) headings << table->horizontalHeaderItem(col)->text();
            QStringList lines{headings.join('\t')};
            for (const auto& row : model_.rows()) lines << row.join('\t');
            QApplication::clipboard()->setText(lines.join('\n'));
        });
        menu.addSeparator();
        connect(table, &QTableWidget::cellActivated, this, [this](int row, int) { model_.play(row); });
        connect(table, &QTableWidget::currentCellChanged, this, [this, play](int row) { play->setEnabled(model_.canPlay(row)); });
        const auto update = [=, this] {
            source->setText(model_.source());
            source->setVisible(!model_.source().isEmpty());
            status->setText(model_.status());
            progress->setVisible(model_.busy());
            progress->setValue(model_.progress());
            games->setEnabled(model_.matches() > 0);
            refresh->setEnabled(isVisible() && !model_.busy());
            retry->setVisible(!model_.busy());
            cancel->setEnabled(model_.busy());
            stop->setVisible(model_.busy());
            const auto rows = model_.rows();
            copy->setEnabled(!rows.isEmpty());
            table->setRowCount(static_cast<int>(rows.size()));
            for (int row = 0; row < rows.size(); ++row) {
                for (int col = 0; col < table->columnCount(); ++col) {
                    auto* cell = table->item(row, col);
                    if (!cell) {
                        cell = new QTableWidgetItem;
                        cell->setTextAlignment(col ? Qt::AlignRight | Qt::AlignVCenter : Qt::AlignLeft | Qt::AlignVCenter);
                        table->setItem(row, col, cell);
                    }
                    cell->setText(rows[row][col]);
                }
            }
            play->setEnabled(model_.canPlay(table->currentRow()));
        };
        connect(&model_, &OpeningTreeViewModel::changed, this, update);
        connect(&model_, &OpeningTreeViewModel::progressChanged, progress, [this, progress] {
            progress->setValue(model_.progress());
        });
        update();
    }

protected:
    void showEvent(QShowEvent* event) override
    {
        QWidget::showEvent(event);
        model_.setActive(true);
    }

    void hideEvent(QHideEvent* event) override
    {
        model_.setActive(false);
        QWidget::hideEvent(event);
    }

private:
    OpeningTreeViewModel& model_;
};

}

QWidget* makeOpeningTreePane(OpeningTreeViewModel& model, QMenu& menu)
{
    return new TreePane(model, menu);
}

}
