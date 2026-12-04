#include "workspace.hpp"

#include "windows.hpp"

#include <ocdb/tool_locations.hpp>

#include <titania/application.hpp>
#include <titania/icons.hpp>
#include <titania/settings_window.hpp>

#include <QAction>
#include <QApplication>
#include <QDesktopServices>
#include <QFileDialog>
#include <QInputDialog>
#include <QKeySequence>
#include <QMainWindow>
#include <QMenuBar>
#include <QPushButton>
#include <QTableView>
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

void ocdb::ui::Workspace::addFileCommands(QMenu& file)
{
    file.addSeparator();
    auto* settings = file.addAction(titania::fluentIcon(titania::glyph::settings), tr("Settings"));
    settings->setObjectName(QStringLiteral("settings"));
    settings->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    connect(settings, &QAction::triggered, this, &Workspace::showSettings);
    file.addSeparator();
    auto* exit = file.addAction(tr("E&xit"));
    connect(exit, &QAction::triggered, qApp, &QApplication::closeAllWindows);
}

void ocdb::ui::Workspace::showSettings()
{
    if (!settings_) {
        settings_ = std::make_unique<titania::SettingsWindow>();
    }
    settings_->present();
}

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
    } else {
        addFileCommands(*window->menuBar()->addMenu(tr("&File")));
    }
    if (kind == Window::Database) {
        connect(&viewModel_, &WorkspaceViewModel::gameTableSource, window.get(),
            [parent = window.get()](const QString& name) { parent->setWindowTitle(tr("%1 — Homebase").arg(name)); });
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
    connect(about, &QAction::triggered, window.get(), [parent = window.get()] { titania::showAbout(parent); });
    return window;
}

void ocdb::ui::Workspace::addImportMenu(QMainWindow& window)
{
    auto* fileMenu = window.menuBar()->addMenu(tr("&File"));
    auto* open = fileMenu->addAction(tr("&Open Database…"));
    open->setShortcut(QKeySequence::Open);
    auto* clipbase = fileMenu->addAction(tr("Show &Clipbase"));
    fileMenu->addSeparator();
    auto* import = fileMenu->addAction(tr("Import &PGN…"));
    import->setObjectName(QStringLiteral("importPgn"));
    auto* importEncoded = fileMenu->addAction(tr("Import PGN with &Encoding…"));
    auto* save = fileMenu->addAction(tr("&Save Clipbase as Database…"));
    auto* exportPgn = fileMenu->addAction(tr("&Export Clipbase as PGN…"));
    addFileCommands(*fileMenu);
    using Encoding = WorkspaceViewModel::PgnTextEncoding;

    connect(open, &QAction::triggered, &window, [this, parent = &window] {
        const auto directory = QFileDialog::getExistingDirectory(parent, tr("Open Homebase Database Folder (.ocdb)"));
        if (!directory.isEmpty()) {
            viewModel_.openGameDatabase(directory);
        }
    });
    connect(clipbase, &QAction::triggered, &viewModel_, &WorkspaceViewModel::showClipbase);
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
        if (info.kind == Window::Database) {
            auto* table = opened->findChild<QTableView*>(QStringLiteral("gameTable"));
            auto* columns = opened->findChild<QPushButton*>(QStringLiteral("gameColumns"));
            if (!table || table->model()->columnCount() < 40 || !columns || !columns->menu()) {
                return false;
            }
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
        auto* settings = opened->findChild<QAction*>(QStringLiteral("settings"));
        if (!settings) {
            return false;
        }
    }
    databases->findChild<QAction*>(QStringLiteral("settings"))->trigger();
    const bool settingsShown = settings_ && settings_->isVisible()
        && settings_->windowTitle() == QStringLiteral("Settings - Homebase");
    if (settings_) {
        settings_->close();
    }
    return settingsShown;
}
