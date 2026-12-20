#include "workspace.hpp"

#include "pgn_source_pane.hpp"
#include "windows.hpp"

#include <ocdb/game_preview_view_model.hpp>
#include <ocdb/board_analysis_view_model.hpp>
#include <ocdb/pgn_source_view_model.hpp>
#include <ocdb/tool_locations.hpp>

#include <titania/application.hpp>
#include <titania/icons.hpp>
#include <titania/settings_window.hpp>

#include <DockManager.h>
#include <DockWidget.h>

#include <QAction>
#include <QApplication>
#include <QDebug>
#include <QDesktopServices>
#include <QFileDialog>
#include <QEventLoop>
#include <QTimer>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeySequence>
#include <QMainWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QTextBrowser>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTableView>
#include <QUrl>

#ifdef Q_OS_WIN
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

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
    WindowInfo{Window::OpeningBooks, "openingBooks", QT_TRANSLATE_NOOP("Workspace", "Opening Books")},
    WindowInfo{Window::PgnTools, "pgnTools", QT_TRANSLATE_NOOP("Workspace", "PGN Tools")},
    WindowInfo{Window::PgnSource, "pgnSource", QT_TRANSLATE_NOOP("Workspace", "PGN Source")}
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
    connect(&viewModel_, &WorkspaceViewModel::boardReplacementRequested, this, [this] {
        viewModel_.resolveBoardReplacement(confirmDiscardBoardEdits());
    });
    // Windows is shutting down, or Setup replaces this version. There is no time for a question.
    connect(qApp, &QGuiApplication::commitDataRequest, this, [this] {
        if (auto* source = sourceModel()) source->commit();
        viewModel_.keepSession();
        ending_ = true;
    }, Qt::DirectConnection);
    qApp->installNativeEventFilter(this);
}

ocdb::ui::Workspace::~Workspace()
{
    qApp->removeNativeEventFilter(this);
}

bool ocdb::ui::Workspace::nativeEventFilter(const QByteArray&, void* message, qintptr*)
{
#ifdef Q_OS_WIN
    // Another program stopped the shutdown, so this session ends normally later. Qt has no signal for it.
    const auto* event = static_cast<const MSG*>(message);
    if (event->message == WM_ENDSESSION && event->wParam == FALSE) {
        ending_ = false;
        viewModel_.session().setKept(false);
    }
#else
    Q_UNUSED(message);
#endif
    return false;
}

void ocdb::ui::Workspace::addFileCommands(QMenu& file)
{
    file.addSeparator();
    auto* settings = file.addAction(titania::fluentIcon(titania::glyph::settings), tr("Settings"));
    settings->setObjectName(QStringLiteral("settings"));
    settings->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    connect(settings, &QAction::triggered, this, &Workspace::showSettings);
    file.addSeparator();
    auto* exit = file.addAction(tr("E&xit"));
    connect(exit, &QAction::triggered, this, [this] {
        auto* source = sourceModel();
        if (!confirmDiscardBoardEdits() || (source && !confirmDiscardSourceEdits(*source, *windows_.at(index(Window::PgnSource))))) return;
        if (viewModel_.boardGame().modified()) viewModel_.boardGame().clear();
        if (source) source->closeFile();
        QApplication::closeAllWindows();
    });
}

ocdb::PgnSourceViewModel* ocdb::ui::Workspace::sourceModel() const
{
    const auto& window = windows_.at(index(Window::PgnSource));
    return window ? window->findChild<PgnSourceViewModel*>() : nullptr;
}

bool ocdb::ui::Workspace::confirmDiscardBoardEdits()
{
    auto* board = windows_.at(index(Window::Board)).get();
    auto& game = viewModel_.boardGame();
    if (game.saving()) {
        board->statusBar()->showMessage(tr("Saving game…"));
        return false;
    }
    if (!game.modified()) return true;
    QMessageBox decision(QMessageBox::Question, tr("Discard unsaved game edits?"),
        tr("You can save your changes from the Board if you keep editing."), QMessageBox::NoButton, board);
    auto* discard = decision.addButton(tr("Discard Changes"), QMessageBox::DestructiveRole);
    auto* cancel = decision.addButton(QMessageBox::Cancel);
    decision.setDefaultButton(cancel);
    decision.exec();
    return decision.clickedButton() == discard;
}

bool ocdb::ui::Workspace::eventFilter(QObject* target, QEvent* event)
{
    if (ending_) return QObject::eventFilter(target, event); // The edits stay in the session folder.
    if (event->type() == QEvent::Close && target == windows_.at(index(Window::Board)).get()) {
        if (!confirmDiscardBoardEdits()) {
            event->ignore();
            return true;
        }
        if (viewModel_.boardGame().modified()) viewModel_.boardGame().clear();
        if (auto* analysis = target->findChild<BoardAnalysisViewModel*>()) analysis->cancel();
    }
    if (event->type() == QEvent::Close && target == windows_.at(index(Window::PgnSource)).get()) {
        auto* source = sourceModel();
        if (!confirmDiscardSourceEdits(*source, *windows_.at(index(Window::PgnSource)))) {
            event->ignore();
            return true;
        }
        source->closeFile(); // Other programs can write to it again.
    }
    return QObject::eventFilter(target, event);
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
    if (!window->isVisible()) {
        window->showMaximized();
    } else if (window->isMinimized()) {
        window->setWindowState(window->windowState() & ~Qt::WindowMinimized);
    }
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
    auto* status = window->statusBar();
    status->setSizeGripEnabled(false);
    if (kind == Window::Databases || kind == Window::Database) {
        addImportMenu(*window);
        connect(&viewModel_, &WorkspaceViewModel::jobStarted, status, [status](const QString& message) {
            status->showMessage(message);
        });
        const auto showResult = [status](bool, const QString& message) { status->showMessage(message, 6000); };
        connect(&viewModel_, &WorkspaceViewModel::importFinished, status, showResult);
        connect(&viewModel_, &WorkspaceViewModel::clipbaseOutputFinished, status, showResult);
    } else {
        addFileCommands(*window->menuBar()->addMenu(tr("&File")));
    }
    if (kind == Window::Database) {
        connect(&viewModel_, &WorkspaceViewModel::gameTableSource, window.get(),
            [parent = window.get()](const QString& name) { parent->setWindowTitle(tr("%1 — Homebase").arg(name)); });
    }
    buildWindow(*window, kind, viewModel_);
    if (kind == Window::Board || kind == Window::PgnSource) window->installEventFilter(this);
    if (auto* view = window->findChild<QMenu*>(QStringLiteral("dockViews"))) {
        view->addSeparator();
        auto* fullScreen = view->addAction(tr("Full Screen"));
        fullScreen->setObjectName(QStringLiteral("fullScreen"));
        fullScreen->setShortcut(QKeySequence(Qt::Key_F11));
        connect(fullScreen, &QAction::triggered, window.get(), [parent = window.get(), wasMaximized = false]() mutable {
            if (!parent->isFullScreen()) {
                wasMaximized = parent->isMaximized();
                parent->showFullScreen();
            } else {
                // Restore the native frame before maximizing it on Windows.
                parent->showNormal();
                if (wasMaximized) parent->showMaximized();
            }
        });
    }

    auto* windowMenu = window->menuBar()->addMenu(tr("&Window"));
    for (const auto& entry : windowInfo) {
        auto* action = windowMenu->addAction(title(entry));
        action->setObjectName(QStringLiteral("open_") + QString::fromLatin1(entry.name));
        action->setShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(index(entry.kind) + 1)));
        connect(action, &QAction::triggered, &viewModel_, [this, target = entry.kind] { viewModel_.openWindow(target); });
    }
    if (kind == Window::Database) {
        auto* tools = window->menuBar()->addMenu(tr("&Tools"));
        tools->addAction(window->findChild<QAction*>(QStringLiteral("normalizePlayerNames")));
        tools->addAction(window->findChild<QAction*>(QStringLiteral("normalizeWithCustomList")));
        tools->addAction(window->findChild<QAction*>(QStringLiteral("exportPlayerNames")));
    }
    if (kind == Window::PgnSource) window->menuBar()->addMenu(window->findChild<QMenu*>(QStringLiteral("sourceToolCommands")));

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
    open->setObjectName(QStringLiteral("openDatabase"));
    open->setShortcut(QKeySequence::Open);
    auto* clipbase = fileMenu->addAction(tr("Show &Clipbase"));
    fileMenu->addSeparator();
    auto* import = fileMenu->addAction(tr("Import &PGN…"));
    import->setObjectName(QStringLiteral("importPgn"));
    auto* importEncoded = fileMenu->addAction(tr("Import PGN with &Encoding…"));
    auto* save = fileMenu->addAction(tr("&Save Clipbase as Database…"));
    auto* exportPgn = fileMenu->addAction(tr("&Export Clipbase as PGN…"));
    if (window.objectName() == QStringLiteral("databases")) {
        fileMenu->addSeparator();
        fileMenu->addAction(tr("Remove from List"))->setObjectName(QStringLiteral("forgetDatabase"));
        fileMenu->addAction(tr("Delete Database…"))->setObjectName(QStringLiteral("deleteDatabase"));
        addSessionCommands(window);
        auto* maintenance = new QMenu(tr("&Database"), &window);
        maintenance->setObjectName(QStringLiteral("databaseCommands"));
        maintenance->addAction(tr("&Check Database"))->setObjectName(QStringLiteral("checkDatabase"));
        maintenance->addAction(tr("C&ompact Database"))->setObjectName(QStringLiteral("compactDatabase"));
        maintenance->addAction(tr("Copy &Readable Games…"))->setObjectName(QStringLiteral("copyReadableGames"));
    }
    addFileCommands(*fileMenu);
    using Encoding = WorkspaceViewModel::PgnTextEncoding;

    connect(open, &QAction::triggered, &window, [this, parent = &window] {
        const auto recent = QSettings().value(QStringLiteral("databases/recent")).toStringList();
        const auto start = recent.isEmpty() ? QString{} : QFileInfo(recent.front()).absolutePath();
        const auto directory = QFileDialog::getExistingDirectory(parent, tr("Open Homebase Database Folder (.ocdb)"), start);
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

// Commands of the message about work from an earlier session.
void ocdb::ui::Workspace::addSessionCommands(QMainWindow& window)
{
    auto* restore = new QAction(tr("Restore Work"), &window);
    restore->setObjectName(QStringLiteral("restoreSession"));
    connect(restore, &QAction::triggered, &window, [this, parent = &window] {
        const auto& board = viewModel_.boardGame();
        const auto* source = sourceModel();
        if (board.modified() || board.saving() || board.restoring() || (source && (source->busy() || source->modified()))) {
            parent->statusBar()->showMessage(tr("Save or discard the current changes on the Board and in PGN Source first."), 10000);
            return;
        }
        viewModel_.restoreEarlierSession();
    });
    auto* discard = new QAction(tr("Discard Work…"), &window);
    discard->setObjectName(QStringLiteral("discardSession"));
    connect(discard, &QAction::triggered, &window, [this, parent = &window] {
        QMessageBox decision(QMessageBox::Question, tr("Discard unsaved work?"),
            tr("%1\n\nIt cannot be restored afterwards.").arg(viewModel_.earlierSession()), QMessageBox::NoButton, parent);
        decision.setTextFormat(Qt::PlainText);
        auto* confirm = decision.addButton(tr("Discard Work"), QMessageBox::DestructiveRole);
        auto* cancel = decision.addButton(QMessageBox::Cancel);
        decision.setDefaultButton(cancel);
        decision.setEscapeButton(cancel);
        decision.exec();
        if (decision.clickedButton() == confirm) viewModel_.discardEarlierSession();
    });
}

bool ocdb::ui::Workspace::smokeTest()
{
    auto* databases = windows_.at(index(Window::Databases)).get();
    if (!databases || !databases->isVisible() || !databases->centralWidget() ||
        !databases->findChild<QAction*>(QStringLiteral("importPgn")) || !databases->findChild<QAction*>(QStringLiteral("openDatabase")) ||
        !databases->findChild<QAction*>(QStringLiteral("checkDatabase")) || !databases->findChild<QAction*>(QStringLiteral("compactDatabase"))) {
        return false;
    }
    for (const auto& info : windowInfo) {
        auto* action = databases->findChild<QAction*>(QStringLiteral("open_") + QString::fromLatin1(info.name));
        if (!action) {
            return false;
        }
        action->trigger();
        auto* opened = windows_.at(index(info.kind)).get();
        if (!opened || !opened->isWindow() || !opened->isVisible() || !opened->isMaximized() || opened->isFullScreen() ||
            !opened->centralWidget() || !opened->statusBar()->isVisible()) {
            qWarning() << "Workspace window failed its startup check:" << title(info)
                << (opened ? opened->windowState() : Qt::WindowStates{});
            return false;
        }
        if (info.kind == Window::Database) {
            auto* table = opened->findChild<QTableView*>(QStringLiteral("gameTable"));
            auto* columns = opened->findChild<QPushButton*>(QStringLiteral("gameColumns"));
            auto* tabs = opened->findChild<QTabWidget*>(QStringLiteral("databaseTabs"));
            if (!table || table->model()->columnCount() < 40 || !columns || !columns->menu() || !tabs || tabs->count() != 5 ||
                !opened->findChild<QTableView*>(QStringLiteral("crosstable")) || !opened->findChild<QAction*>(QStringLiteral("showCrosstable")) ||
                !opened->findChild<QTableView*>(QStringLiteral("ratingsTable")) || !opened->findChild<QAction*>(QStringLiteral("calculateRatings")) ||
                !opened->findChild<QTableView*>(QStringLiteral("playersTable")) ||
                !opened->findChild<QTableView*>(QStringLiteral("tournamentsTable")) ||
                !opened->findChild<QWidget*>(QStringLiteral("previewChessBoard"))) {
                return false;
            }
        }
        if (info.kind == Window::Board) {
            auto* fullScreen = opened->findChild<QAction*>(QStringLiteral("fullScreen"));
            auto* manager = qobject_cast<ads::CDockManager*>(opened->centralWidget());
            auto* annotations = manager ? manager->findDockWidget(QStringLiteral("annotations")) : nullptr;
            auto* analysis = manager ? manager->findDockWidget(QStringLiteral("analysis")) : nullptr;
            auto* syzygy = manager ? manager->findDockWidget(QStringLiteral("syzygy")) : nullptr;
            if (!fullScreen || !opened->findChild<QTextBrowser*>(QStringLiteral("previewMoves")) ||
                !opened->findChild<QAction*>(QStringLiteral("saveBoardGame")) ||
                !annotations || !annotations->findChild<QWidget*>(QStringLiteral("boardAnnotations")) ||
                !analysis || !analysis->findChild<QWidget*>(QStringLiteral("stockfishAnalysis")) ||
                !syzygy || !syzygy->findChild<QTableView*>(QStringLiteral("syzygyMoves")) ||
                !opened->findChild<QAction*>(QStringLiteral("manageSyzygyFiles")) ||
                !opened->findChild<QWidget*>(QStringLiteral("boardEvaluationBar")) ||
                !opened->findChild<QTextBrowser*>(QStringLiteral("gameNotation")) ||
                !opened->findChild<QTableView*>(QStringLiteral("scoreSheet")) ||
                !opened->findChild<QWidget*>(QStringLiteral("boardExplorer")) ||
                !opened->findChild<QTableView*>(QStringLiteral("openingTreeMoves")) ||
                !opened->findChild<QWidget*>(QStringLiteral("boardSurvey"))) {
                qWarning() << "Board is missing a required dock pane or control.";
                return false;
            }
            auto* tree = opened->findChild<QTableView*>(QStringLiteral("openingTreeMoves"));
            auto* showTree = opened->findChild<QAction*>(QStringLiteral("showOpeningTree"));
            auto* play = opened->findChild<QAction*>(QStringLiteral("playTreeMove"));
            auto* matches = opened->findChild<QAction*>(QStringLiteral("showPositionGames"));
            auto* games = windows_.at(index(Window::Database))->findChild<QTableView*>(QStringLiteral("gameTable"));
            if (!showTree || !play || !matches || !games) return false;
            const auto waitFor = [](auto ready) {
                QEventLoop loop;
                QTimer poll;
                connect(&poll, &QTimer::timeout, &loop, [&] { if (ready()) loop.quit(); });
                poll.start(10);
                QTimer::singleShot(5000, &loop, &QEventLoop::quit);
                if (!ready()) loop.exec();
                return ready();
            };
            viewModel_.queueTournamentGames(QStringLiteral("smoke"),
                "[White \"A\"]\n1.e4 e5 1-0\n\n[White \"B\"]\n1.e4 c5 *\n\n[White \"C\"]\n1.d4 *\n", 3);
            viewModel_.showClipbase();
            if (!waitFor([&] { return games->model()->rowCount() == 3; })) return false;
            viewModel_.openGameOnBoard(0);
            showTree->trigger();
            if (!waitFor([&] { return tree->isVisible() && tree->model()->rowCount() == 2; })) return false;
            tree->setCurrentIndex(tree->model()->index(0, 0));
            if (!play->isEnabled() || tree->currentIndex().data().toString() != QStringLiteral("e4")) return false;
            play->trigger();
            if (!waitFor([&] { return matches->isEnabled() && viewModel_.boardGame().ply() == 1; })) return false;
            matches->trigger();
            if (!waitFor([&] { return games->model()->rowCount() == 2; })) return false;
            action->trigger();
            fullScreen->trigger();
            if (!opened->isFullScreen()) {
                qWarning() << "Board failed to enter fullscreen:" << opened->windowState();
                return false;
            }
            fullScreen->trigger();
            if (opened->isFullScreen() || !opened->isMaximized()) {
                qWarning() << "Board failed to restore its maximized window:" << opened->windowState();
                return false;
            }
        }
        if (info.kind == Window::EngineTournaments) {
            auto* results = opened->findChild<QTableView*>(QStringLiteral("tournamentResults"));
            if (!opened->findChild<QAction*>(QStringLiteral("startTournament")) || !results ||
                !opened->findChild<QTableView*>(QStringLiteral("tournamentStandings"))) return false;
            opened->showNormal();
            opened->resize(1024, 680);
            QApplication::processEvents();
            if (results->width() < 285) {
                qWarning() << "Tournament results are too narrow at the default restored window size:" << results->width();
                return false;
            }
        }
        if (info.kind == Window::PgnTools && (!opened->findChild<QAction*>(QStringLiteral("runPgnExtract")) ||
            !opened->findChild<QWidget*>(QStringLiteral("pgnExtractSources")) || !opened->findChild<QWidget*>(QStringLiteral("extractSplit")))) {
            return false;
        }
        if (info.kind == Window::PgnSource) {
            auto* source = opened->findChild<PgnSourceViewModel*>();
            auto* editor = opened->findChild<QPlainTextEdit*>(QStringLiteral("sourceEditor"));
            auto* games = opened->findChild<QTableView*>(QStringLiteral("sourceGames"));
            // A pane behind another tab is not a child of the window.
            auto* manager = qobject_cast<ads::CDockManager*>(opened->centralWidget());
            auto* values = manager ? manager->findDockWidget(QStringLiteral("sourceValues")) : nullptr;
            auto* problems = manager ? manager->findDockWidget(QStringLiteral("sourceProblems")) : nullptr;
            QTemporaryDir area;
            QFile file(area.filePath(QStringLiteral("smoke.pgn")));
            if (!source || !editor || !games || !opened->findChild<QWidget*>(QStringLiteral("sourceBoard")) ||
                !opened->findChild<QTableView*>(QStringLiteral("sourceTags")) || !values || !values->findChild<QTableView*>(QStringLiteral("sourceValues")) ||
                !problems || !problems->findChild<QTableView*>(QStringLiteral("sourceProblems")) || !file.open(QIODevice::WriteOnly)) {
                qWarning() << "PGN Source is missing a required dock pane or control.";
                return false;
            }
            file.write("[White \"A\"]\n\n1. e4 *\n\n[White \"B\"]\n\n1. d4 *\n");
            file.close();
            viewModel_.openPgnSource(file.fileName());
            QEventLoop loop;
            QTimer poll;
            const auto ready = [&] { return !source->busy() && games->model()->rowCount() == 2 && source->position(); };
            connect(&poll, &QTimer::timeout, &loop, [&] { if (ready()) loop.quit(); });
            poll.start(10);
            QTimer::singleShot(5000, &loop, &QEventLoop::quit);
            loop.exec();
            if (!ready() || !editor->toPlainText().contains(QStringLiteral("1. e4 *"))) return false;
            source->closeFile();
            if (source->isOpen() || games->model()->rowCount() != 0) return false;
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
