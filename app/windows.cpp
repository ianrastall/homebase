#include "windows.hpp"

#include "book_pane.hpp"

#include <ocdb/game_table_model.hpp>

#include <titania/docking.hpp>

#include <DockManager.h>
#include <DockWidget.h>

#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QTableView>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace {

QLabel* emptyPanel(const QString& message)
{
    auto* label = new QLabel(message);
    label->setAlignment(Qt::AlignCenter);
    label->setWordWrap(true);
    label->setMargin(16);
    label->setMinimumSize(120, 72);
    return label;
}

QTreeView* emptyTable(const QStringList& columns)
{
    auto* view = new QTreeView;
    auto* model = new QStandardItemModel(view);
    model->setHorizontalHeaderLabels(columns);
    view->setModel(model);
    view->setRootIsDecorated(false);
    view->setUniformRowHeights(true);
    view->setAlternatingRowColors(true);
    view->header()->setSectionResizeMode(QHeaderView::Stretch);
    return view;
}

ads::CDockWidget* dock(ads::CDockManager& manager, const char* name, const QString& title, QWidget* content)
{
    auto* panel = new ads::CDockWidget(&manager, title);
    panel->setObjectName(QString::fromLatin1(name));
    panel->setWidget(content);
    return panel;
}

QWidget* jobPanel(ocdb::WorkspaceViewModel& viewModel)
{
    auto* widget = new QWidget;
    auto* layout = new QHBoxLayout(widget);
    auto* message = new QLabel(QObject::tr("No running jobs"), widget);
    message->setWordWrap(true);
    auto* progress = new QProgressBar(widget);
    progress->hide();
    auto* cancel = new QPushButton(QObject::tr("Cancel"), widget);
    cancel->hide();
    layout->addWidget(message, 3);
    layout->addWidget(progress, 1);
    layout->addWidget(cancel);

    QObject::connect(cancel, &QPushButton::clicked, &viewModel, &ocdb::WorkspaceViewModel::cancelImport);
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::jobStarted, widget, [=](const QString& text) {
        message->setText(text);
        progress->setRange(0, 0);
        progress->show();
        cancel->show();
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::importProgress, widget,
        [=](quint64 games, quint64 bytes, quint64 total, qint64 elapsed) {
            const QLocale locale;
            const auto read = locale.formattedDataSize(static_cast<qint64>(bytes), 1);
            const auto size = locale.formattedDataSize(static_cast<qint64>(total), 1);
            QString text = total == 0 ? QObject::tr("%1 games · %2 read") : QObject::tr("%1 games · %2 of %3 read");
            text = text.arg(locale.toString(games), read);
            if (total != 0) {
                text = text.arg(size);
                progress->setRange(0, 1000);
                progress->setValue(static_cast<int>(std::min(1000.0, 1000.0 * static_cast<double>(bytes) / static_cast<double>(total))));
            }
            if (elapsed >= 1000) {
                const auto speed = 1000.0 * static_cast<double>(games) / static_cast<double>(elapsed);
                text += QObject::tr(" · %1 games/s").arg(locale.toString(speed, 'f', 0));
            }
            message->setText(text);
        });
    const auto finished = [=](bool, const QString& text) {
        message->setText(text);
        progress->hide();
        cancel->hide();
    };
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::importFinished, widget, finished);
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::clipbaseOutputFinished, widget, finished);
    if (viewModel.importing()) {
        message->setText(QObject::tr("Working with Clipbase…"));
        progress->setRange(0, 0);
        progress->show();
        cancel->show();
    }
    return widget;
}

void buildDatabases(ads::CDockManager& manager, ocdb::WorkspaceViewModel& viewModel)
{
    auto* databases = emptyTable({
        QObject::tr("Name"), QObject::tr("Games"), QObject::tr("Size"), QObject::tr("Modified"), QObject::tr("Format")
    });
    auto* model = static_cast<QStandardItemModel*>(databases->model());
    auto* count = new QStandardItem(QLocale().toString(viewModel.clipbaseGames()));
    model->appendRow({new QStandardItem(QObject::tr("Clipbase")), count, new QStandardItem, new QStandardItem,
        new QStandardItem(QObject::tr("Session"))});
    databases->setEditTriggers(QAbstractItemView::NoEditTriggers);
    databases->setSelectionBehavior(QAbstractItemView::SelectRows);
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::clipbaseChanged, databases,
        [count](quint64 games) { count->setText(QLocale().toString(games)); });
    QObject::connect(databases, &QTreeView::activated, &viewModel, &ocdb::WorkspaceViewModel::showClipbase);
    manager.setCentralWidget(dock(manager, "databases", QObject::tr("Databases"), databases));
    manager.addDockWidget(ads::LeftDockWidgetArea, dock(manager, "locations", QObject::tr("Locations"),
        emptyPanel(QObject::tr("No locations added"))));
    manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "jobs", QObject::tr("Jobs"),
        jobPanel(viewModel)));
}

QPushButton* columnPicker(QWidget* pane, QHeaderView* header, const QList<ocdb::GameTableColumn>& columns)
{
    auto* button = new QPushButton(QObject::tr("Columns"), pane);
    button->setObjectName(QStringLiteral("gameColumns"));
    auto* menu = new QMenu(button);
    button->setMenu(menu);
    QSettings settings;
    QList<QAction*> actions;
    for (int i = 0; i < columns.size(); ++i) {
        const auto& column = columns.at(i);
        const auto key = QStringLiteral("games/columns/") + column.tag;
        auto* action = menu->addAction(column.title);
        actions.push_back(action);
        action->setCheckable(true);
        action->setChecked(settings.value(key, column.initiallyVisible).toBool());
        header->setSectionHidden(i, !action->isChecked());
        QObject::connect(action, &QAction::toggled, header, [=](bool visible) {
            if (!visible && header->hiddenSectionCount() == header->count() - 1 && !header->isSectionHidden(i)) {
                action->setChecked(true);
                return;
            }
            header->setSectionHidden(i, !visible);
            QSettings().setValue(key, visible);
        });
    }
    menu->addSeparator();
    auto* reset = menu->addAction(QObject::tr("Restore default columns"));
    const auto restore = [actions, columns, header] {
        for (int i = 0; i < columns.size(); ++i) {
            if (columns.at(i).initiallyVisible) actions.at(i)->setChecked(true);
        }
        for (int i = 0; i < columns.size(); ++i) {
            if (!columns.at(i).initiallyVisible) actions.at(i)->setChecked(false);
            header->moveSection(header->visualIndex(i), i);
        }
    };
    QObject::connect(reset, &QAction::triggered, header, restore);
    if (header->hiddenSectionCount() == header->count()) restore();
    return button;
}

QWidget* gameTablePane(ocdb::WorkspaceViewModel& viewModel)
{
    using Work = ocdb::WorkspaceViewModel::GameTableWork;
    constexpr auto pageSize = ocdb::WorkspaceViewModel::pageSize;
    struct Page {
        quint64 first = 0;
        quint64 total = 0;
        quint64 sourceTotal = 0;
        QString title;
        QString status;
        int orderColumn = -1;
        bool descending = false;
        bool busy = false;
    };
    const auto page = std::make_shared<Page>();
    auto* pane = new QWidget;
    auto* layout = new QVBoxLayout(pane);
    auto* table = new QTableView(pane);
    table->setObjectName(QStringLiteral("gameTable"));
    QStringList titles;
    const auto columns = ocdb::WorkspaceViewModel::gameTableColumns();
    for (const auto& column : columns) titles.push_back(column.title);
    auto* model = new ocdb::GameTableModel(std::move(titles), table);
    table->setModel(model);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    auto* header = table->horizontalHeader();
    header->setSectionsClickable(true);
    header->setSectionsMovable(true);
    header->setSortIndicatorShown(false);
    for (int i = 0; i < columns.size(); ++i) {
        const auto& tag = columns.at(i).tag;
        const int width = tag == "White" || tag == "Black" || tag == "Opening" || tag == "Event" ? 185
            : tag == "PlyCount" || tag == "ECO" || tag == "Round" || tag == "Result" ? 80 : 135;
        header->resizeSection(i, std::max(width, header->fontMetrics().horizontalAdvance(columns.at(i).title) + 30));
    }

    auto* toolbar = new QHBoxLayout;
    auto* source = new QLabel(pane);
    auto* cancel = new QPushButton(QObject::tr("Cancel"), pane);
    cancel->hide();
    toolbar->addWidget(source, 1);
    toolbar->addWidget(cancel);
    toolbar->addWidget(columnPicker(pane, header, columns));
    auto* filters = new QHBoxLayout;
    const auto filterField = [pane, filters](const QString& name, const QString& hint, int stretch) {
        auto* field = new QLineEdit(pane);
        field->setAccessibleName(name);
        field->setPlaceholderText(name);
        field->setToolTip(hint);
        filters->addWidget(field, stretch);
        return field;
    };
    auto* player = filterField(QObject::tr("Player"), QObject::tr("Name contains this text as White or Black"), 2);
    auto* event = filterField(QObject::tr("Event"), QObject::tr("Event name contains this text"), 2);
    auto* year = filterField(QObject::tr("Year"), QObject::tr("Four-digit year from the game date"), 1);
    year->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("([0-9]{4})?")), year));
    auto* apply = new QPushButton(QObject::tr("Apply filters"), pane);
    auto* clear = new QPushButton(QObject::tr("Clear filters"), pane);
    filters->addWidget(apply);
    filters->addWidget(clear);
    auto* navigation = new QHBoxLayout;
    auto* previous = new QPushButton(QObject::tr("Previous page"), pane);
    auto* next = new QPushButton(QObject::tr("Next page"), pane);
    auto* pageNumber = new QSpinBox(pane);
    pageNumber->setAccessibleName(QObject::tr("Page number"));
    pageNumber->setPrefix(QObject::tr("Page "));
    pageNumber->setMinimum(1);
    pageNumber->setKeyboardTracking(false);
    auto* go = new QPushButton(QObject::tr("Go"), pane);
    auto* details = new QLabel(pane);
    navigation->addWidget(details, 1);
    navigation->addWidget(pageNumber);
    navigation->addWidget(go);
    navigation->addWidget(previous);
    navigation->addWidget(next);
    layout->addLayout(toolbar);
    layout->addLayout(filters);
    layout->addWidget(table, 1);
    layout->addLayout(navigation);

    const auto refreshFilters = [=] {
        const bool available = !page->busy && page->sourceTotal > 0;
        for (auto* field : {player, event, year}) field->setEnabled(available);
        apply->setEnabled(available && year->hasAcceptableInput());
        clear->setEnabled(available && (!player->text().isEmpty() || !event->text().isEmpty() || !year->text().isEmpty()));
    };
    const auto refreshNavigation = [=](bool busy) {
        page->busy = busy;
        const auto pages = page->total == 0 ? 1 : (page->total - 1) / pageSize + 1;
        pageNumber->setMaximum(static_cast<int>(pages));
        pageNumber->setValue(static_cast<int>(page->first / pageSize + 1));
        pageNumber->setEnabled(!busy && pages > 1);
        go->setEnabled(pageNumber->isEnabled());
        previous->setEnabled(!busy && page->first != 0);
        next->setEnabled(!busy && page->first + pageSize < page->total);
        header->setSectionsClickable(!busy && page->total > 0);
        refreshFilters();
    };
    const auto showOrder = [=] {
        if (page->orderColumn >= 0) {
            header->setSortIndicator(page->orderColumn, page->descending ? Qt::DescendingOrder : Qt::AscendingOrder);
        }
        header->setSortIndicatorShown(page->orderColumn >= 0);
    };
    QObject::connect(header, &QHeaderView::sectionClicked, pane, [=, &viewModel](int column) {
        showOrder();
        viewModel.sortGameTable(column, page->orderColumn == column && !page->descending);
    });
    QObject::connect(cancel, &QPushButton::clicked, &viewModel, &ocdb::WorkspaceViewModel::cancelGameTableWork);
    for (auto* field : {player, event, year}) QObject::connect(field, &QLineEdit::textChanged, pane, refreshFilters);
    QObject::connect(apply, &QPushButton::clicked, pane, [=, &viewModel] {
        viewModel.filterGameTable(player->text(), event->text(), year->text());
    });
    QObject::connect(clear, &QPushButton::clicked, pane, [=, &viewModel] {
        player->clear();
        event->clear();
        year->clear();
        viewModel.filterGameTable({}, {}, {});
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableFilter, pane,
        [=](const QString& playerText, const QString& eventText, const QString& yearText) {
            player->setText(playerText);
            event->setText(eventText);
            year->setText(yearText);
        });
    QObject::connect(previous, &QPushButton::clicked, pane, [=, &viewModel] {
        viewModel.loadGameTablePage(page->first - pageSize);
    });
    QObject::connect(next, &QPushButton::clicked, pane, [=, &viewModel] {
        viewModel.loadGameTablePage(page->first + pageSize);
    });
    const auto jump = [=, &viewModel] {
        viewModel.loadGameTablePage(static_cast<quint64>(pageNumber->value() - 1) * pageSize);
    };
    QObject::connect(go, &QPushButton::clicked, pane, jump);
    QObject::connect(pageNumber, &QSpinBox::returnPressed, pane, jump);
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableSource, pane, [=](const QString& title, quint64 games, quint64 sourceGames) {
        page->title = title;
        page->total = games;
        page->sourceTotal = sourceGames;
        source->setText(title);
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableOrder, pane, [=](int column, bool descending) {
        page->orderColumn = column;
        page->descending = descending;
        showOrder();
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableBusy, pane, [=](bool busy, Work work) {
        refreshNavigation(busy);
        cancel->setVisible(busy && work != Work::Loading);
        const auto activity = work == Work::Filtering ? QObject::tr("Filtering games…")
            : work == Work::Sorting ? QObject::tr("Sorting games…") : QObject::tr("Loading games…");
        details->setText(busy ? activity : page->status);
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableScan, pane, [=](quint64 scanned, quint64 total, Work work) {
        const QLocale locale;
        if (work == Work::Filtering) {
            details->setText(QObject::tr("Filtering games · %1 of %2 scanned").arg(locale.toString(scanned), locale.toString(total)));
        } else {
            details->setText(scanned == total ? QObject::tr("Ordering %1 games…").arg(locale.toString(total))
                : QObject::tr("Sorting games · %1 of %2 scanned").arg(locale.toString(scanned), locale.toString(total)));
        }
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTablePageReady, pane,
        [=](quint64 first, const QList<QStringList>& rows, const QString& error) {
        if (!error.isEmpty()) {
            page->status = error;
            details->setText(error);
            return;
        }
        page->first = first;
        model->setPage(rows);
        table->scrollToTop();
        const QLocale locale;
        if (page->total == 0) {
            page->status = page->sourceTotal == 0 ? QObject::tr("%1 is empty").arg(page->title) : QObject::tr("No games match the filters");
            return;
        }
        const auto count = page->total == page->sourceTotal ? QObject::tr("Games %1–%2 of %3") : QObject::tr("Matches %1–%2 of %3");
        page->status = count.arg(locale.toString(first + 1),
                locale.toString(first + static_cast<quint64>(rows.size())), locale.toString(page->total));
    });
    details->setText(QObject::tr("Loading games…"));
    refreshNavigation(true);
    const auto games = viewModel.clipbaseGames();
    viewModel.loadGameTablePage(games == 0 ? 0 : ((games - 1) / pageSize) * pageSize);
    return pane;
}

void buildDatabase(ads::CDockManager& manager, ocdb::WorkspaceViewModel& viewModel)
{
    manager.setCentralWidget(dock(manager, "databaseContents", QObject::tr("Games"), gameTablePane(viewModel)));
    manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "jobs", QObject::tr("Jobs"), jobPanel(viewModel)));
}

void buildBoard(ads::CDockManager& manager)
{
    manager.setCentralWidget(dock(manager, "board", QObject::tr("Board"), emptyPanel(QObject::tr("No game open"))));
    auto* notation = new QTabWidget;
    for (const auto& title : {QObject::tr("Text"), QObject::tr("Table"), QObject::tr("Tree"), QObject::tr("PGN")}) {
        notation->addTab(emptyPanel(QObject::tr("No notation to display")), title);
    }
    manager.addDockWidget(ads::RightDockWidgetArea, dock(manager, "notation", QObject::tr("Notation"), notation));
    manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "analysis", QObject::tr("Analysis"),
        emptyPanel(QObject::tr("No engine running"))));
}

void buildEngineTournaments(ads::CDockManager& manager)
{
    manager.setCentralWidget(dock(manager, "tournaments", QObject::tr("Tournaments"), emptyTable({
        QObject::tr("Name"), QObject::tr("Format"), QObject::tr("Games"), QObject::tr("Status")
    })));
    manager.addDockWidget(ads::RightDockWidgetArea, dock(manager, "standings", QObject::tr("Standings"),
        emptyTable({QObject::tr("Engine"), QObject::tr("Games"), QObject::tr("Score")})));
    manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "eventLog", QObject::tr("Event Log"),
        emptyPanel(QObject::tr("No tournament selected"))));
}

}

void ocdb::ui::buildWindow(QMainWindow& window, WorkspaceViewModel::Window kind, WorkspaceViewModel& viewModel)
{
    auto* manager = new ads::CDockManager(&window);
    window.setCentralWidget(manager);
    titania::styleDockManager(*manager);

    using Window = WorkspaceViewModel::Window;
    switch (kind) {
    case Window::Databases:
        buildDatabases(*manager, viewModel);
        break;
    case Window::Database:
        buildDatabase(*manager, viewModel);
        break;
    case Window::Board:
        buildBoard(*manager);
        break;
    case Window::EngineTournaments:
        buildEngineTournaments(*manager);
        break;
    case Window::OpeningBooks: {
        const auto books = makeBookPanes(&window);
        manager->setCentralWidget(dock(*manager, "bookMoves", QObject::tr("Book Moves"), books.browser));
        manager->addDockWidget(ads::RightDockWidgetArea, dock(*manager, "bookTools", QObject::tr("Book Tools"), books.tools));
        break;
    }
    }

    auto* viewMenu = window.menuBar()->addMenu(QObject::tr("&View"));
    viewMenu->setObjectName(QStringLiteral("dockViews"));
    const auto panels = manager->dockWidgetsMap();
    for (auto* panel : panels) {
        if (panel != manager->centralWidget()) {
            viewMenu->addAction(panel->toggleViewAction());
        }
    }
}
