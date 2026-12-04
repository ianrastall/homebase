#include "windows.hpp"

#include "theme.hpp"

#include <DockManager.h>
#include <DockWidget.h>

#include <QHeaderView>
#include <QLabel>
#include <QMainWindow>
#include <QMenuBar>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTreeView>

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

void buildDatabases(ads::CDockManager& manager)
{
    manager.setCentralWidget(dock(manager, "databases", QObject::tr("Databases"), emptyTable({
        QObject::tr("Name"), QObject::tr("Games"), QObject::tr("Size"), QObject::tr("Modified"), QObject::tr("Format")
    })));
    manager.addDockWidget(ads::LeftDockWidgetArea, dock(manager, "locations", QObject::tr("Locations"),
        emptyPanel(QObject::tr("No locations added"))));
    manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "jobs", QObject::tr("Jobs"),
        emptyPanel(QObject::tr("No running jobs"))));
}

void buildDatabase(ads::CDockManager& manager)
{
    auto* tabs = new QTabWidget;
    tabs->addTab(emptyTable({QObject::tr("White"), QObject::tr("Black"), QObject::tr("Result"),
        QObject::tr("Event"), QObject::tr("Date")}), QObject::tr("Games"));
    tabs->addTab(emptyTable({QObject::tr("Player"), QObject::tr("Games"), QObject::tr("Rating")}),
        QObject::tr("Players"));
    tabs->addTab(emptyTable({QObject::tr("Event"), QObject::tr("Site"), QObject::tr("Date"), QObject::tr("Games")}),
        QObject::tr("Tournaments"));
    manager.setCentralWidget(dock(manager, "databaseContents", QObject::tr("Database"), tabs));
    manager.addDockWidget(ads::RightDockWidgetArea, dock(manager, "preview", QObject::tr("Preview"),
        emptyPanel(QObject::tr("No game selected"))));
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

void ocdb::ui::buildWindow(QMainWindow& window, WorkspaceViewModel::Window kind)
{
    auto* manager = new ads::CDockManager(&window);
    window.setCentralWidget(manager);
    styleDockManager(*manager);

    using Window = WorkspaceViewModel::Window;
    switch (kind) {
    case Window::Databases:
        buildDatabases(*manager);
        break;
    case Window::Database:
        buildDatabase(*manager);
        break;
    case Window::Board:
        buildBoard(*manager);
        break;
    case Window::EngineTournaments:
        buildEngineTournaments(*manager);
        break;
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
