#include "workspace.hpp"

#include "windows.hpp"

#include <ocdb/tool_locations.hpp>

#include <QAction>
#include <QApplication>
#include <QDesktopServices>
#include <QKeySequence>
#include <QMainWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QUrl>

namespace {

using Window = ocdb::WorkspaceViewModel::Window;

struct WindowInfo {
    Window kind;
    const char* name;
    const char* title;
};

constexpr std::array windowInfo{
    WindowInfo{Window::Databases, "databases", QT_TRANSLATE_NOOP("Workspace", "Databases")},
    WindowInfo{Window::Database, "database", QT_TRANSLATE_NOOP("Workspace", "Database")},
    WindowInfo{Window::Board, "board", QT_TRANSLATE_NOOP("Workspace", "Board")},
    WindowInfo{Window::EngineTournaments, "engineTournaments", QT_TRANSLATE_NOOP("Workspace", "Engine Tournaments")}
};

constexpr std::size_t index(Window kind)
{
    return static_cast<std::size_t>(kind);
}

QString title(const WindowInfo& info)
{
    return QCoreApplication::translate("Workspace", info.title);
}

}

ocdb::ui::Workspace::Workspace(WorkspaceViewModel& viewModel)
    : viewModel_(viewModel)
{
    connect(&viewModel_, &WorkspaceViewModel::windowRequested, this, &Workspace::showWindow);
}

ocdb::ui::Workspace::~Workspace() = default;

void ocdb::ui::Workspace::showWindow(Window kind)
{
    auto& window = windows_.at(index(kind));
    if (!window) {
        window = createWindow(kind);
    }
    if (window->isMinimized()) {
        window->setWindowState(window->windowState() & ~Qt::WindowMinimized);
    }
    window->show();
    window->raise();
    window->activateWindow();
}

std::unique_ptr<QMainWindow> ocdb::ui::Workspace::createWindow(Window kind)
{
    auto window = std::make_unique<QMainWindow>();
    const auto& info = windowInfo.at(index(kind));
    window->setObjectName(QString::fromLatin1(info.name));
    window->setWindowTitle(tr("%1 — Homebase").arg(title(info)));
    window->resize(1024, 680);
    buildWindow(*window, kind);

    auto* windowMenu = window->menuBar()->addMenu(tr("&Window"));
    for (const auto& entry : windowInfo) {
        auto* action = windowMenu->addAction(title(entry));
        action->setObjectName(QStringLiteral("open_") + QString::fromLatin1(entry.name));
        action->setShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(index(entry.kind) + 1)));
        connect(action, &QAction::triggered, &viewModel_, [this, target = entry.kind] { viewModel_.openWindow(target); });
    }

    auto* helpMenu = window->menuBar()->addMenu(tr("&Help"));
    const auto toolsDirectory = services::bundledToolsDirectory();
    if (toolsDirectory.exists()) {
        auto* toolsAction = helpMenu->addAction(tr("Open tools folder"));
        connect(toolsAction, &QAction::triggered, window.get(), [path = toolsDirectory.absolutePath()] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
    }
    auto* about = helpMenu->addAction(tr("About Homebase"));
    connect(about, &QAction::triggered, window.get(), [this, parent = window.get()] {
        QMessageBox::about(parent, tr("About Homebase"), tr("Open Chess Database %1").arg(viewModel_.version()));
    });
    return window;
}

bool ocdb::ui::Workspace::smokeTest()
{
    auto* databases = windows_.at(index(Window::Databases)).get();
    if (!databases || !databases->isVisible() || !databases->centralWidget()) {
        return false;
    }
    for (const auto& info : windowInfo) {
        auto* action = databases->findChild<QAction*>(QStringLiteral("open_") + QString::fromLatin1(info.name));
        if (!action) {
            return false;
        }
        action->trigger();
        auto* opened = windows_.at(index(info.kind)).get();
        if (!opened || !opened->isWindow() || !opened->isVisible() || !opened->centralWidget()) {
            return false;
        }
        auto* viewMenu = opened->findChild<QMenu*>(QStringLiteral("dockViews"));
        if (!viewMenu || viewMenu->actions().isEmpty()) {
            return false;
        }
        auto* panel = viewMenu->actions().front();
        panel->trigger();
        if (panel->isChecked()) {
            return false;
        }
        panel->trigger();
        if (!panel->isChecked()) {
            return false;
        }
        if (info.kind != Window::Databases) {
            opened->close();
            action->trigger();
            if (windows_.at(index(info.kind)).get() != opened || !opened->isVisible()) {
                return false;
            }
        }
    }
    return true;
}
