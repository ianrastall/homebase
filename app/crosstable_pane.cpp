#include "crosstable_pane.hpp"

#include <ocdb/crosstable_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <QAbstractItemModel>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

QWidget* ocdb::ui::makeCrosstablePane(WorkspaceViewModel& workspace, QMenu& commands)
{
    using Layout = CrosstableViewModel::Layout;
    auto& model = workspace.crosstable();
    auto* pane = new QWidget;
    pane->setObjectName(QStringLiteral("crosstablePane"));
    pane->setBackgroundRole(QPalette::Window);
    pane->setAutoFillBackground(true);
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* table = new QTableView(pane);
    table->setObjectName(QStringLiteral("crosstable"));
    table->setAccessibleName(QObject::tr("Crosstable"));
    table->setModel(model.model());
    table->setAlternatingRowColors(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->verticalHeader()->hide();
    layout->addWidget(table, 1);

    auto* status = new QLabel(pane);
    status->setObjectName(QStringLiteral("crosstableStatus"));
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(status);

    auto* open = commands.addAction(QObject::tr("Open Game"));
    open->setObjectName(QStringLiteral("openCrosstableGame"));
    auto* copy = commands.addAction(QObject::tr("Copy Crosstable"));
    auto* save = commands.addAction(QObject::tr("Export Crosstable as CSV…"));
    commands.addSeparator();
    auto& layoutCommands = *commands.addMenu(QObject::tr("Layout"));
    auto* buttons = new QHBoxLayout;
    const auto button = [pane, buttons](QAction* action) {
        auto* control = new QToolButton(pane);
        control->setToolButtonStyle(Qt::ToolButtonTextOnly);
        control->setDefaultAction(action);
        buttons->addWidget(control);
    };
    for (auto* action : {open, copy, save}) button(action);
    buttons->addStretch();
    auto* layouts = new QActionGroup(pane);
    auto* choice = new QComboBox(pane);
    choice->setObjectName(QStringLiteral("crosstableLayout"));
    auto* label = new QLabel(QObject::tr("Layout"), pane);
    label->setBuddy(choice);
    buttons->addWidget(label);
    buttons->addWidget(choice);
    const std::pair<Layout, QString> choices[]{{Layout::Automatic, QObject::tr("Automatic")},
        {Layout::Opponents, QObject::tr("By Opponent")}, {Layout::Rounds, QObject::tr("By Round")}};
    for (const auto& [value, text] : choices) {
        auto* action = layoutCommands.addAction(text);
        action->setCheckable(true);
        action->setChecked(model.layout() == value);
        layouts->addAction(action);
        const int index = choice->count();
        choice->addItem(text);
        if (action->isChecked()) choice->setCurrentIndex(index);
        QObject::connect(action, &QAction::triggered, pane, [&model, value, choice, index] {
            choice->setCurrentIndex(index);
            model.setLayout(value);
        });
    }
    QObject::connect(choice, &QComboBox::activated, pane, [layouts](int index) { layouts->actions().at(index)->trigger(); });
    layout->addLayout(buttons);

    const auto selectedGames = [table, &model] { return model.games(table->currentIndex().row(), table->currentIndex().column()); };
    const auto refresh = [=, &model] {
        open->setEnabled(!selectedGames().isEmpty());
        copy->setEnabled(table->model()->rowCount() > 0);
        save->setEnabled(copy->isEnabled());
        status->setText(model.status().isEmpty() ? QObject::tr("The crosstable uses the games listed in the Games tab.") : model.status());
    };
    const auto sizeColumns = [table, &model] {
        auto* headings = table->horizontalHeader();
        const auto results = model.resultColumns();
        const int width = std::clamp(table->fontMetrics().horizontalAdvance(u'w') * results.characters + 16, 36, 220);
        for (int column = 0; column < table->model()->columnCount(); ++column) {
            if (column >= results.first && column < results.first + results.count) {
                headings->resizeSection(column, width);
            } else {
                const auto title = table->model()->headerData(column, Qt::Horizontal).toString();
                headings->resizeSection(column, column == 1 ? 220 : std::max(48, headings->fontMetrics().horizontalAdvance(title) + 24));
            }
        }
    };
    QObject::connect(table->model(), &QAbstractItemModel::modelReset, pane, sizeColumns);
    QObject::connect(&model, &CrosstableViewModel::changed, pane, refresh);
    QObject::connect(table->selectionModel(), &QItemSelectionModel::currentChanged, pane, refresh);

    const auto openSelected = [=, &model] {
        const auto cell = table->currentIndex();
        const auto games = selectedGames();
        if (games.size() < 2) {
            model.openGame(cell.row(), cell.column(), 0);
            return;
        }
        // A long engine match lists only its first games.
        QMenu list(pane);
        for (int i = 0; i < std::min<qsizetype>(games.size(), 30); ++i) {
            auto text = games[i];
            list.addAction(text.replace(u'&', QStringLiteral("&&")))->setData(i);
        }
        if (const auto* chosen = list.exec(table->viewport()->mapToGlobal(table->visualRect(cell).bottomLeft())))
            model.openGame(cell.row(), cell.column(), chosen->data().toInt());
    };
    QObject::connect(open, &QAction::triggered, pane, openSelected);
    QObject::connect(table, &QTableView::activated, pane, openSelected);
    QObject::connect(copy, &QAction::triggered, pane, [&model] { QApplication::clipboard()->setText(model.tabSeparated()); });
    QObject::connect(save, &QAction::triggered, pane, [=, &model] {
        QFileDialog dialog(pane, QObject::tr("Export Crosstable"), {}, QObject::tr("CSV files (*.csv)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(QStringLiteral("csv"));
        if (dialog.exec() == QDialog::Accepted) model.exportCsv(dialog.selectedFiles().value(0));
    });
    sizeColumns();
    refresh();
    return pane;
}
