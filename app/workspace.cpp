#include "workspace.hpp"

#include "windows.hpp"

#include <ocdb/tool_locations.hpp>

#include <QAction>
#include <QApplication>
#include <QDesktopServices>
#include <QFileDialog>
#include <QInputDialog>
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
    WindowInfo{Window::Database, "database", QT_TRANSLATE_NOOP("Workspace", "Clipbase")},
    WindowInfo{Window::Board, "board", QT_TRANSLATE_NOOP("Workspace", "Board")},
    WindowInfo{Window::EngineTournaments, "engineTournaments", QT_TRANSLATE_NOOP("Workspace", "Engine Tournaments")},
    WindowInfo{Window::OpeningBooks, "openingBooks", QT_TRANSLATE_NOOP("Workspace", "Opening Books")}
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
    if (kind == Window::Databases || kind == Window::Database) {
        addImportMenu(*window);
    }
    buildWindow(*window, kind, viewModel_);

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

void ocdb::ui::Workspace::addImportMenu(QMainWindow& window)
{
    auto* fileMenu = window.menuBar()->addMenu(tr("&File"));
    auto* import = fileMenu->addAction(tr("Import &PGN…"));
    import->setObjectName(QStringLiteral("importPgn"));
    auto* importEncoded = fileMenu->addAction(tr("Import PGN with &Encoding…"));
    auto* save = fileMenu->addAction(tr("&Save Clipbase as Database…"));
    auto* exportPgn = fileMenu->addAction(tr("&Export Clipbase as PGN…"));
    using Encoding = WorkspaceViewModel::PgnTextEncoding;

    connect(import, &QAction::triggered, &window, [this, parent = &window] {
        const auto input = QFileDialog::getOpenFileName(parent, tr("Import PGN"), {}, tr("PGN files (*.pgn)"));
        if (!input.isEmpty()) {
            viewModel_.importToClipbase(input, Encoding::mixed_utf8_windows1252);
        }
    });
    connect(importEncoded, &QAction::triggered, &window, [this, parent = &window] {
        const auto input = QFileDialog::getOpenFileName(parent, tr("Import PGN"), {}, tr("PGN files (*.pgn)"));
        if (input.isEmpty()) {
            return;
        }
        const QString utf8 = QStringLiteral("UTF-8");
        const QString latin1 = QStringLiteral("ISO-8859-1 (Latin-1)");
        const QString mixed = tr("Mixed UTF-8 and Windows-1252");
        bool accepted = false;
        const auto encoding = QInputDialog::getItem(parent, tr("PGN encoding"), tr("Text encoding"),
            {utf8, latin1, mixed}, 0, false, &accepted);
        if (accepted) {
            const auto mode = encoding == mixed ? Encoding::mixed_utf8_windows1252
                : encoding == latin1 ? Encoding::latin1 : Encoding::utf8;
            viewModel_.importToClipbase(input, mode);
        }
    });
    const auto outputPath = [parent = &window](const QString& title, const QString& filter, const QString& suffix) {
        QFileDialog output(parent, title, {}, filter);
        output.setAcceptMode(QFileDialog::AcceptSave);
        output.setDefaultSuffix(suffix);
        output.setOption(QFileDialog::DontConfirmOverwrite);
        return output.exec() == QDialog::Accepted ? output.selectedFiles().value(0) : QString{};
    };
    connect(save, &QAction::triggered, &window, [this, outputPath] {
        const auto output = outputPath(tr("Save Clipbase"), tr("Homebase databases (*.ocdb)"), QStringLiteral("ocdb"));
        if (!output.isEmpty()) {
            viewModel_.saveClipbase(output);
        }
    });
    connect(exportPgn, &QAction::triggered, &window, [this, outputPath] {
        const auto output = outputPath(tr("Export Clipbase"), tr("PGN files (*.pgn)"), QStringLiteral("pgn"));
        if (!output.isEmpty()) {
            viewModel_.exportClipbase(output);
        }
    });
    const auto refresh = [this, import, importEncoded, save, exportPgn] {
        const bool available = !viewModel_.importing();
        import->setEnabled(available);
        importEncoded->setEnabled(available);
        save->setEnabled(available && viewModel_.clipbaseGames() != 0);
        exportPgn->setEnabled(save->isEnabled());
    };
    connect(&viewModel_, &WorkspaceViewModel::clipbaseChanged, &window, refresh);
    connect(&viewModel_, &WorkspaceViewModel::importingChanged, &window, refresh);
    refresh();
}

bool ocdb::ui::Workspace::smokeTest()
{
    auto* databases = windows_.at(index(Window::Databases)).get();
    if (!databases || !databases->isVisible() || !databases->centralWidget() ||
        !databases->findChild<QAction*>(QStringLiteral("importPgn"))) {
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
