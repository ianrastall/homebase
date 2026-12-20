#include "catalog_pane.hpp"

#include <ocdb/workspace_view_model.hpp>

#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

QWidget* ocdb::ui::makeCatalogPane(WorkspaceViewModel& workspace, GameCatalogViewModel::Section section,
    QAction* templateAction, QAction* normalizeAction, QAction* crosstableAction)
{
    const bool players = section == GameCatalogViewModel::Section::Players;
    auto& catalog = workspace.catalog();
    auto* pane = new QWidget;
    pane->setBackgroundRole(QPalette::Base);
    pane->setAutoFillBackground(true);
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* tools = new QHBoxLayout;
    auto* search = new QLineEdit(pane);
    const auto searchLabel = players ? QObject::tr("Player name") : QObject::tr("Event or site");
    search->setPlaceholderText(searchLabel);
    search->setAccessibleName(searchLabel);
    auto* find = new QPushButton(QObject::tr("Find"), pane);
    auto* clear = new QPushButton(QObject::tr("Clear"), pane);
    tools->addWidget(search, 1);
    tools->addWidget(find);
    tools->addWidget(clear);
    layout->addLayout(tools);

    auto* table = new QTableView(pane);
    table->setObjectName(players ? QStringLiteral("playersTable") : QStringLiteral("tournamentsTable"));
    table->setAccessibleName(players ? QObject::tr("Players") : QObject::tr("Tournaments"));
    table->setModel(catalog.model(section));
    table->setAlternatingRowColors(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->verticalHeader()->hide();
    auto* headings = table->horizontalHeader();
    for (int column = 0; column < table->model()->columnCount(); ++column) {
        const auto title = table->model()->headerData(column, Qt::Horizontal).toString();
        headings->resizeSection(column, std::max(column == 0 ? 200 : !players && column == 1 ? 212 : 90,
            headings->fontMetrics().horizontalAdvance(title) + 24));
    }
    headings->setSectionResizeMode(0, QHeaderView::Stretch);
    layout->addWidget(table, 1);

    auto* footer = new QHBoxLayout;
    auto* status = new QLabel(pane);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    auto* retry = new QPushButton(QObject::tr("Load summaries"), pane);
    auto* cancel = new QPushButton(QObject::tr("Cancel"), pane);
    auto* open = new QPushButton(QObject::tr("Show games"), pane);
    footer->addWidget(status, 1);
    for (auto* action : {templateAction, normalizeAction, crosstableAction}) {
        if (!action) continue;
        auto* button = new QToolButton(pane);
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        footer->addWidget(button);
    }
    footer->addWidget(retry);
    footer->addWidget(cancel);
    footer->addWidget(open);
    layout->addLayout(footer);

    const auto tableBusy = std::make_shared<bool>(false);
    const auto refresh = [=, &catalog] {
        const bool canSearch = catalog.ready() && !catalog.busy();
        search->setEnabled(canSearch);
        find->setEnabled(canSearch && search->text().trimmed() != catalog.query(section));
        clear->setEnabled(canSearch && (!search->text().isEmpty() || !catalog.query(section).isEmpty()));
        cancel->setVisible(catalog.busy());
        retry->setVisible(catalog.hasSources() && !catalog.ready() && !catalog.busy());
        open->setEnabled(canSearch && !*tableBusy && table->currentIndex().isValid());
        if (crosstableAction) crosstableAction->setEnabled(open->isEnabled());
        if (!catalog.status().isEmpty()) {
            status->setText(catalog.status());
        } else if (!catalog.hasSources()) {
            status->setText(QObject::tr("Open a database or import PGN to see summaries"));
        } else {
            const auto count = table->model()->rowCount();
            const auto type = players ? (count == 1 ? QObject::tr("%1 player") : QObject::tr("%1 players"))
                : (count == 1 ? QObject::tr("%1 tournament") : QObject::tr("%1 tournaments"));
            status->setText(type.arg(QLocale().toString(count)));
        }
    };
    QObject::connect(&catalog, &GameCatalogViewModel::stateChanged, pane, refresh);
    QObject::connect(&catalog, &GameCatalogViewModel::searchesChanged, pane, [=, &catalog] { search->setText(catalog.query(section)); });
    QObject::connect(&catalog, &GameCatalogViewModel::scanProgress, pane, [status](quint64 scanned, quint64 total) {
        const QLocale locale;
        status->setText(scanned == total ? QObject::tr("Combining summaries…")
            : QObject::tr("Reading game headers · %1 of %2").arg(locale.toString(scanned), locale.toString(total)));
    });
    QObject::connect(&workspace, &WorkspaceViewModel::gameTableBusy, pane, [tableBusy, refresh](bool busy) {
        *tableBusy = busy;
        refresh();
    });
    QObject::connect(search, &QLineEdit::textChanged, pane, refresh);
    QObject::connect(table->selectionModel(), &QItemSelectionModel::currentChanged, pane, refresh);
    QObject::connect(find, &QPushButton::clicked, pane, [=, &catalog] { catalog.search(section, search->text()); });
    QObject::connect(clear, &QPushButton::clicked, pane, [=, &catalog] { search->clear(); catalog.search(section, {}); });
    QObject::connect(retry, &QPushButton::clicked, &catalog, &GameCatalogViewModel::load);
    QObject::connect(cancel, &QPushButton::clicked, &catalog, &GameCatalogViewModel::cancel);
    const auto showGames = [=, &catalog](const QModelIndex& row) {
        if (open->isEnabled()) catalog.showGames(section, row.row());
    };
    QObject::connect(table, &QTableView::activated, pane, showGames);
    QObject::connect(open, &QPushButton::clicked, pane, [=] { showGames(table->currentIndex()); });
    if (crosstableAction) QObject::connect(crosstableAction, &QAction::triggered, pane, [=] { showGames(table->currentIndex()); });
    refresh();
    return pane;
}
