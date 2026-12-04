#include "windows.hpp"

#include "theme.hpp"
#include "book_pane.hpp"

#include <DockManager.h>
#include <DockWidget.h>

#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMainWindow>
#include <QMenuBar>
#include <QStandardItemModel>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>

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
    QObject::connect(databases, &QTreeView::activated, &viewModel,
        [&viewModel] { viewModel.openWindow(ocdb::WorkspaceViewModel::Window::Database); });
    manager.setCentralWidget(dock(manager, "databases", QObject::tr("Databases"), databases));
    manager.addDockWidget(ads::LeftDockWidgetArea, dock(manager, "locations", QObject::tr("Locations"),
        emptyPanel(QObject::tr("No locations added"))));
    manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "jobs", QObject::tr("Jobs"),
        jobPanel(viewModel)));
}

QWidget* clipbasePage(ocdb::WorkspaceViewModel& viewModel)
{
    auto* pane = new QWidget;
    auto* layout = new QVBoxLayout(pane);
    auto* table = emptyTable({QObject::tr("White"), QObject::tr("Black"), QObject::tr("Result"),
        QObject::tr("Event"), QObject::tr("Date")});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    auto* model = static_cast<QStandardItemModel*>(table->model());
    auto* navigation = new QHBoxLayout;
    auto* previous = new QPushButton(QObject::tr("Previous page"), pane);
    auto* next = new QPushButton(QObject::tr("Next page"), pane);
    auto* details = new QLabel(pane);
    previous->setEnabled(false);
    next->setEnabled(false);
    navigation->addWidget(details, 1);
    navigation->addWidget(previous);
    navigation->addWidget(next);
    layout->addWidget(table, 1);
    layout->addLayout(navigation);

    constexpr auto pageSize = ocdb::WorkspaceViewModel::pageSize;
    const auto load = [=, &viewModel](quint64 first) {
        pane->setProperty("pageFirst", QVariant::fromValue(first));
        previous->setEnabled(false);
        next->setEnabled(false);
        viewModel.loadClipbasePage(first);
    };
    QObject::connect(previous, &QPushButton::clicked, pane, [=] {
        const auto first = pane->property("pageFirst").toULongLong();
        load(first >= pageSize ? first - pageSize : 0);
    });
    QObject::connect(next, &QPushButton::clicked, pane, [=] {
        load(pane->property("pageFirst").toULongLong() + pageSize);
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::clipbaseChanged, pane, [=](quint64 games) {
        load(games == 0 ? 0 : ((games - 1) / pageSize) * pageSize);
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::clipbasePageReady, pane,
        [=, &viewModel](quint64 first, const QList<QStringList>& rows, const QString& error) {
            model->removeRows(0, model->rowCount());
            for (const auto& row : rows) {
                QList<QStandardItem*> items;
                for (const auto& cell : row) {
                    items.push_back(new QStandardItem(cell));
                }
                model->appendRow(items);
            }
            const auto total = viewModel.clipbaseGames();
            if (!error.isEmpty()) {
                details->setText(error);
            } else if (total == 0) {
                details->setText(QObject::tr("Clipbase is empty"));
            } else {
                const QLocale locale;
                details->setText(QObject::tr("Games %1–%2 of %3").arg(locale.toString(first + 1),
                    locale.toString(first + static_cast<quint64>(rows.size())), locale.toString(total)));
            }
            previous->setEnabled(first != 0);
            next->setEnabled(first + pageSize < total);
        });
    const auto games = viewModel.clipbaseGames();
    load(games == 0 ? 0 : ((games - 1) / pageSize) * pageSize);
    return pane;
}

void buildDatabase(ads::CDockManager& manager, ocdb::WorkspaceViewModel& viewModel)
{
    manager.setCentralWidget(dock(manager, "databaseContents", QObject::tr("Clipbase"), clipbasePage(viewModel)));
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
    styleDockManager(*manager);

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
