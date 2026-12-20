#include "windows.hpp"

#include "book_pane.hpp"
#include "board_annotations.hpp"
#include "board_analysis_pane.hpp"
#include "board_explorer.hpp"
#include "board_notation.hpp"
#include "opening_tree_pane.hpp"
#include "board_syzygy_pane.hpp"
#include "chessboard_widget.hpp"
#include "pgn_extract_pane.hpp"
#include "pgn_source_pane.hpp"
#include "ratings_pane.hpp"
#include "tournament_panes.hpp"
#include "catalog_pane.hpp"
#include "crosstable_pane.hpp"
#include "game_preview_pane.hpp"

#include <ocdb/game_preview_view_model.hpp>
#include <ocdb/board_analysis_view_model.hpp>
#include <ocdb/board_syzygy_view_model.hpp>
#include <ocdb/crosstable_view_model.hpp>
#include <ocdb/pgn_extract_view_model.hpp>
#include <ocdb/pgn_source_view_model.hpp>
#include <ocdb/tournament_view_model.hpp>
#include <ocdb/game_table_model.hpp>

#include <titania/docking.hpp>

#include <DockManager.h>
#include <DockAreaWidget.h>
#include <DockWidget.h>

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QKeySequence>
#include <QLineEdit>
#include <QLocale>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPalette>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardItemModel>
#include <QStatusBar>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <memory>
#include <numeric>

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
    content->setBackgroundRole(QPalette::Base);
    content->setAutoFillBackground(true);
    panel->setWidget(content, ads::CDockWidget::ForceNoScrollArea);
    return panel;
}

void sizeThreePaneLayout(ads::CDockManager& manager, ads::CDockAreaWidget* side, const QList<int>& sizes)
{
    auto* splitter = qobject_cast<QSplitter*>(side->parentWidget());
    if (!splitter || splitter->count() != sizes.size()) return;
    // ADS normally gives all window resize changes to the central pane.
    for (int pane = 0; pane < splitter->count(); ++pane) splitter->setStretchFactor(pane, 1);
    manager.setSplitterSizes(side, sizes);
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
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::jobProgress, widget, [=](quint64 done, quint64 total) {
        progress->setRange(0, 1000);
        progress->setValue(total == 0 ? 0 : static_cast<int>(1000.0 * static_cast<double>(std::min(done, total)) / static_cast<double>(total)));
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

// What the last check of a database found.
QWidget* reportPane(ocdb::WorkspaceViewModel& viewModel, const std::function<void()>& show)
{
    auto* pane = new QWidget;
    auto* layout = new QVBoxLayout(pane);
    auto* summary = new QLabel(QObject::tr("Select a database and choose Check Database."), pane);
    summary->setTextFormat(Qt::PlainText);
    summary->setWordWrap(true);
    auto* problems = emptyTable({QObject::tr("Game"), QObject::tr("Problem")});
    problems->setObjectName(QStringLiteral("databaseProblems"));
    problems->setEditTriggers(QAbstractItemView::NoEditTriggers);
    problems->header()->setSectionResizeMode(QHeaderView::Interactive);
    problems->header()->resizeSection(0, 110);
    problems->header()->setStretchLastSection(true);
    problems->hide();
    layout->addWidget(summary);
    layout->addWidget(problems, 1);
    layout->addStretch();
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::databaseReported, pane, [=](const ocdb::DatabaseReport& report) {
        summary->setText(QObject::tr("%1: %2").arg(QFileInfo(report.database).fileName(), report.summary));
        auto* model = static_cast<QStandardItemModel*>(problems->model());
        model->removeRows(0, model->rowCount());
        for (const auto& problem : report.problems) {
            auto* text = new QStandardItem(problem.text);
            text->setToolTip(problem.text);
            model->appendRow({new QStandardItem(problem.game ? QLocale().toString(*problem.game) : QString{}), text});
        }
        problems->setVisible(!report.problems.isEmpty());
        show();
    });
    return pane;
}

void buildDatabases(ads::CDockManager& manager, QMainWindow& window, ocdb::WorkspaceViewModel& viewModel)
{
    auto* databases = emptyTable({
        QObject::tr("Name"), QObject::tr("Games"), QObject::tr("Size"), QObject::tr("Modified"), QObject::tr("Format")
    });
    auto* headers = databases->header();
    headers->setSectionResizeMode(QHeaderView::Interactive);
    headers->setSectionResizeMode(0, QHeaderView::Stretch);
    headers->resizeSection(1, 96);
    headers->resizeSection(2, 96);
    headers->resizeSection(3, 128);
    headers->resizeSection(4, 84);
    auto* model = static_cast<QStandardItemModel*>(databases->model());
    auto* count = new QStandardItem(QLocale().toString(viewModel.clipbaseGames()));
    model->appendRow({new QStandardItem(QObject::tr("Clipbase")), count, new QStandardItem, new QStandardItem,
        new QStandardItem(QObject::tr("Session"))});
    const auto insertDatabase = [model](int row, const QString& path, const QString& games) {
        auto* name = new QStandardItem(QFileInfo(path).fileName());
        name->setData(path, Qt::UserRole);
        name->setToolTip(QDir::toNativeSeparators(path));
        model->insertRow(row, {name, new QStandardItem(games), new QStandardItem, new QStandardItem,
            new QStandardItem(QObject::tr("OCDB"))});
    };
    const auto key = QStringLiteral("databases/recent");
    const auto recent = QSettings().value(key).toStringList();
    for (const auto& path : recent) insertDatabase(model->rowCount(), path, {});
    databases->setEditTriggers(QAbstractItemView::NoEditTriggers);
    databases->setSelectionBehavior(QAbstractItemView::SelectRows);
    const auto selectedPath = [=] {
        const auto row = databases->currentIndex().row();
        return row > 0 ? model->index(row, 0).data(Qt::UserRole).toString() : QString{};
    };
    const auto rowFor = [model](const QString& path) {
        for (int row = 1; row < model->rowCount(); ++row) {
            if (model->index(row, 0).data(Qt::UserRole).toString().compare(path, Qt::CaseInsensitive) == 0) return row;
        }
        return -1;
    };
    const auto persist = [model, key] {
        QStringList paths;
        for (int row = 1; row < model->rowCount(); ++row) paths.push_back(model->index(row, 0).data(Qt::UserRole).toString());
        QSettings().setValue(key, paths);
    };
    const auto forget = [model, rowFor, persist](const QString& path) {
        if (const auto row = rowFor(path); row > 0) {
            model->removeRow(row);
            persist();
        }
    };
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::clipbaseChanged, databases,
        [count](quint64 games) { count->setText(QLocale().toString(games)); });
    QObject::connect(databases, &QTreeView::activated, databases, [=, &viewModel](const QModelIndex& cell) {
        const auto path = model->index(cell.row(), 0).data(Qt::UserRole).toString();
        if (path.isEmpty()) viewModel.showClipbase();
        else viewModel.openGameDatabase(path);
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::databaseReady, databases,
        [=](const QString& directory, quint64 games) {
            const auto path = QDir::cleanPath(QFileInfo(directory).absoluteFilePath());
            if (const auto row = rowFor(path); row > 0) model->removeRow(row);
            insertDatabase(1, path, games == 0 ? QString{} : QLocale().toString(games));
            constexpr int maximumRecent = 12;
            if (model->rowCount() > maximumRecent + 1) model->removeRow(maximumRecent + 1);
            persist();
        });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::databaseRemoved, databases, forget);

    auto* pane = new QWidget;
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);
    auto* actions = new QHBoxLayout;
    const auto addButton = [&](const QString& id) {
        auto* button = new QToolButton(pane);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setDefaultAction(window.findChild<QAction*>(id));
        actions->addWidget(button);
    };
    for (const auto& id : {QStringLiteral("openDatabase"), QStringLiteral("importPgn")}) {
        addButton(id);
    }
    actions->addStretch();
    auto* removeAction = window.findChild<QAction*>(QStringLiteral("forgetDatabase"));
    auto* deleteAction = window.findChild<QAction*>(QStringLiteral("deleteDatabase"));
    addButton(QStringLiteral("forgetDatabase"));
    addButton(QStringLiteral("deleteDatabase"));
    auto* checkAction = window.findChild<QAction*>(QStringLiteral("checkDatabase"));
    auto* compactAction = window.findChild<QAction*>(QStringLiteral("compactDatabase"));
    auto* copyAction = window.findChild<QAction*>(QStringLiteral("copyReadableGames"));
    const auto busy = std::make_shared<bool>(false);
    const auto refresh = [=, &viewModel] {
        const bool saved = !selectedPath().isEmpty();
        checkAction->setEnabled(saved && !viewModel.importing());
        compactAction->setEnabled(saved && !*busy && !viewModel.importing());
        copyAction->setEnabled(checkAction->isEnabled());
        removeAction->setEnabled(saved && !viewModel.importing());
        deleteAction->setEnabled(saved && !*busy && !viewModel.importing());
    };
    QObject::connect(databases->selectionModel(), &QItemSelectionModel::currentChanged, pane, refresh);
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::importingChanged, pane, refresh);
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableBusy, pane, [busy, refresh](bool active) {
        *busy = active;
        refresh();
    });
    QObject::connect(removeAction, &QAction::triggered, pane, [=] { forget(selectedPath()); });
    QObject::connect(deleteAction, &QAction::triggered, pane, [=, &viewModel, &window] {
        const auto path = selectedPath();
        if (path.isEmpty()) return;
        QMessageBox confirm(QMessageBox::Warning, QObject::tr("Delete Database?"),
            QObject::tr("Move this database folder to the Recycle Bin?\n\n%1").arg(QDir::toNativeSeparators(path)),
            QMessageBox::NoButton, &window);
        confirm.setTextFormat(Qt::PlainText);
        auto* move = confirm.addButton(QObject::tr("Delete Database"), QMessageBox::DestructiveRole);
        auto* cancel = confirm.addButton(QMessageBox::Cancel);
        confirm.setDefaultButton(cancel);
        confirm.setEscapeButton(cancel);
        confirm.exec();
        if (confirm.clickedButton() == move) viewModel.deleteDatabase(path);
    });
    QObject::connect(checkAction, &QAction::triggered, pane, [=, &viewModel] { viewModel.checkDatabase(selectedPath()); });
    QObject::connect(compactAction, &QAction::triggered, pane, [=, &viewModel] { viewModel.compactDatabase(selectedPath()); });
    QObject::connect(copyAction, &QAction::triggered, pane, [=, &viewModel, &window] {
        const QFileInfo source(selectedPath());
        QFileDialog output(&window, QObject::tr("Copy Readable Games"), source.absolutePath(), QObject::tr("Homebase databases (*.ocdb)"));
        output.setAcceptMode(QFileDialog::AcceptSave);
        output.setDefaultSuffix(QStringLiteral("ocdb"));
        output.setOption(QFileDialog::DontConfirmOverwrite);
        output.selectFile(QObject::tr("%1 readable games").arg(source.completeBaseName()) + QStringLiteral(".ocdb"));
        if (output.exec() == QDialog::Accepted) viewModel.copyReadableGames(source.filePath(), output.selectedFiles().value(0));
    });
    databases->setContextMenuPolicy(Qt::ActionsContextMenu);
    auto* separator = new QAction(databases);
    separator->setSeparator(true);
    databases->addActions({checkAction, compactAction, copyAction, separator, removeAction, deleteAction});
    refresh();
    auto* earlier = new QWidget(pane);
    earlier->setObjectName(QStringLiteral("earlierSession"));
    auto* earlierLayout = new QHBoxLayout(earlier);
    earlierLayout->setContentsMargins(0, 0, 0, 0);
    auto* earlierText = new QLabel(earlier);
    earlierText->setTextFormat(Qt::PlainText);
    earlierText->setWordWrap(true);
    earlierLayout->addWidget(earlierText, 1);
    for (const auto& id : {QStringLiteral("restoreSession"), QStringLiteral("discardSession")}) {
        auto* action = window.findChild<QAction*>(id);
        auto* button = new QPushButton(action->text(), earlier);
        QObject::connect(button, &QPushButton::clicked, action, &QAction::trigger);
        earlierLayout->addWidget(button);
    }
    const auto showEarlier = [=, &viewModel] {
        earlierText->setText(viewModel.earlierSession());
        earlier->setVisible(!earlierText->text().isEmpty());
    };
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::earlierSessionChanged, earlier, showEarlier);
    showEarlier();
    layout->addWidget(earlier);
    layout->addLayout(actions);
    layout->addWidget(databases, 1);
    manager.setCentralWidget(dock(manager, "databases", QObject::tr("Databases"), pane));
    manager.addDockWidget(ads::LeftDockWidgetArea, dock(manager, "locations", QObject::tr("Locations"),
        emptyPanel(QObject::tr("No locations added"))));
    auto* lower = manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "jobs", QObject::tr("Jobs"),
        jobPanel(viewModel)));
    manager.addDockWidget(ads::CenterDockWidgetArea, dock(manager, "databaseCheck", QObject::tr("Check Results"),
        reportPane(viewModel, [&manager] {
            auto* panel = manager.findDockWidget(QStringLiteral("databaseCheck"));
            panel->toggleView(true);
            panel->raise();
            // Beside the short list of jobs there is no room for a list of problems.
            auto* area = panel->dockAreaWidget();
            auto* splitter = area ? qobject_cast<QSplitter*>(area->parentWidget()) : nullptr;
            const auto* report = panel->widget()->findChild<QTreeView*>(QStringLiteral("databaseProblems"));
            if (!splitter || splitter->orientation() != Qt::Vertical || !report || report->isHidden()) return;
            auto sizes = splitter->sizes();
            const auto index = splitter->indexOf(area);
            const auto wanted = std::accumulate(sizes.begin(), sizes.end(), 0) / 3;
            if (sizes.size() < 2 || sizes[index] >= wanted) return;
            auto& other = sizes[index > 0 ? index - 1 : 1];
            const auto moved = std::min(wanted - sizes[index], other / 2);
            other -= moved;
            sizes[index] += moved;
            splitter->setSizes(sizes);
        })), lower);
    lower->setCurrentIndex(0);
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::jobStarted, &manager, [&manager] {
        if (auto* jobs = manager.findDockWidget(QStringLiteral("jobs")); !jobs->isClosed()) jobs->raise(); // It has the Cancel button.
    });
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
        bool scoped = false;
    };
    const auto page = std::make_shared<Page>();
    auto* pane = new QWidget;
    pane->setBackgroundRole(QPalette::Base);
    pane->setAutoFillBackground(true);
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
    auto* scope = new QLabel(pane);
    scope->setTextFormat(Qt::PlainText);
    scope->setWordWrap(true);
    scope->hide();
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
    layout->addWidget(scope);
    layout->addLayout(filters);
    layout->addWidget(table, 1);
    layout->addLayout(navigation);

    const auto refreshFilters = [=] {
        const bool available = !page->busy && page->sourceTotal > 0;
        for (auto* field : {player, event, year}) field->setEnabled(available);
        apply->setEnabled(available && year->hasAcceptableInput());
        clear->setEnabled(!page->busy && (page->scoped || (available &&
            (!player->text().isEmpty() || !event->text().isEmpty() || !year->text().isEmpty()))));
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
        viewModel.clearGameTableFilters();
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableFilter, pane,
        [=](const QString& playerText, const QString& eventText, const QString& yearText, const QString& scopeText) {
            player->setText(playerText);
            event->setText(eventText);
            year->setText(yearText);
            page->scoped = !scopeText.isEmpty();
            scope->setText(scopeText.size() <= 180 ? scopeText : scopeText.left(179) + QChar(0x2026));
            scope->setVisible(page->scoped);
            refreshFilters();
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

void buildDatabase(ads::CDockManager& manager, QMainWindow& window, ocdb::WorkspaceViewModel& viewModel)
{
    using Section = ocdb::GameCatalogViewModel::Section;
    auto* tabs = new QTabWidget;
    tabs->setDocumentMode(true);
    tabs->setObjectName(QStringLiteral("databaseTabs"));
    auto* games = gameTablePane(viewModel);
    auto* table = games->findChild<QTableView*>(QStringLiteral("gameTable"));
    auto* nameTemplate = new QAction(QObject::tr("Export Name Template…"), &window);
    nameTemplate->setObjectName(QStringLiteral("exportPlayerNames"));
    auto* normalize = new QAction(QObject::tr("Normalize Player Names…"), &window);
    normalize->setObjectName(QStringLiteral("normalizePlayerNames"));
    auto* normalizeCustom = new QAction(QObject::tr("Normalize with Custom List…"), &window);
    normalizeCustom->setObjectName(QStringLiteral("normalizeWithCustomList"));
    const auto saveNameFile = [&window](const QString& title, const QString& filter, const QString& suffix) {
        QFileDialog destination(&window, title, {}, filter);
        destination.setAcceptMode(QFileDialog::AcceptSave);
        destination.setDefaultSuffix(suffix);
        destination.setOption(QFileDialog::DontConfirmOverwrite);
        return destination.exec() == QDialog::Accepted ? destination.selectedFiles().value(0) : QString{};
    };
    QObject::connect(nameTemplate, &QAction::triggered, &window, [&, saveNameFile] {
        const auto destination = saveNameFile(QObject::tr("Export Player Name Template"), QObject::tr("Tab-separated text (*.tsv)"),
            QStringLiteral("tsv"));
        if (!destination.isEmpty()) viewModel.writePlayerNameTemplate(destination);
    });
    const auto saveNormalizedDatabase = [saveNameFile] {
        return saveNameFile(QObject::tr("Save Normalized Database Copy"), QObject::tr("Homebase databases (*.ocdb)"),
            QStringLiteral("ocdb"));
    };
    QObject::connect(normalize, &QAction::triggered, &window, [&viewModel, saveNormalizedDatabase] {
        const auto destination = saveNormalizedDatabase();
        if (!destination.isEmpty()) viewModel.normalizePlayerNames(destination);
    });
    QObject::connect(normalizeCustom, &QAction::triggered, &window, [&window, &viewModel, saveNormalizedDatabase] {
        const auto names = QFileDialog::getOpenFileName(&window, QObject::tr("Open Player Name List"), {},
            QObject::tr("Player name lists (*.tsv *.bin)"));
        if (names.isEmpty()) return;
        const auto destination = saveNormalizedDatabase();
        if (!destination.isEmpty()) viewModel.normalizePlayerNames(names, destination);
    });
    const auto playerActions = [=, &viewModel] {
        const bool enabled = viewModel.canProcessPlayerNames();
        nameTemplate->setEnabled(enabled);
        normalize->setEnabled(enabled);
        normalizeCustom->setEnabled(enabled);
    };
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableBusy, &window, playerActions);
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::importingChanged, &window, playerActions);
    playerActions();
    tabs->addTab(games, QObject::tr("Games"));
    tabs->addTab(ocdb::ui::makeCatalogPane(viewModel, Section::Players, nameTemplate, normalize), QObject::tr("Players"));
    auto* crosstableCommands = new QMenu(QObject::tr("&Crosstable"), &window);
    crosstableCommands->setObjectName(QStringLiteral("crosstableCommands"));
    auto* showCrosstable = crosstableCommands->addAction(QObject::tr("Show Tournament Crosstable"));
    showCrosstable->setObjectName(QStringLiteral("showCrosstable"));
    tabs->addTab(ocdb::ui::makeCatalogPane(viewModel, Section::Tournaments, nullptr, nullptr, showCrosstable), QObject::tr("Tournaments"));
    auto* crosstable = ocdb::ui::makeCrosstablePane(viewModel, *crosstableCommands);
    tabs->addTab(crosstable, QObject::tr("Crosstable"));
    // The Tournaments pane handles the command first: it filters the games, which selects the Games tab.
    QObject::connect(showCrosstable, &QAction::triggered, tabs, [tabs, crosstable] { tabs->setCurrentWidget(crosstable); });
    // While the Games tab is busy, its filter is about to replace the listed games.
    const auto tableBusy = std::make_shared<bool>(true);
    const auto activateCrosstable = [=, &viewModel] {
        viewModel.crosstable().setActive(tabs->currentWidget() == crosstable && !*tableBusy);
    };
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableBusy, tabs, [=](bool busy) {
        *tableBusy = busy;
        activateCrosstable();
    });
    QObject::connect(tabs, &QTabWidget::currentChanged, tabs, activateCrosstable);
    auto* ratingCommands = new QMenu(QObject::tr("&Ratings"), &window);
    ratingCommands->setObjectName(QStringLiteral("ratingCommands"));
    tabs->addTab(ocdb::ui::makeRatingsPane(viewModel, *ratingCommands), QObject::tr("Ratings"));
    manager.setCentralWidget(dock(manager, "databaseContents", QObject::tr("Database"), tabs));

    auto* preview = new QWidget;
    auto* layout = new QVBoxLayout(preview);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    const auto panes = ocdb::ui::makeGamePreviewPanes(viewModel.gamePreview(), QObject::tr("Select a game to preview"));
    layout->addWidget(panes.board, 2);
    layout->addWidget(panes.notation, 1);
    auto* previewDock = dock(manager, "gamePreview", QObject::tr("Game Preview"), preview);
    manager.addDockWidget(ads::RightDockWidgetArea, previewDock);

    auto* delay = new QTimer(table);
    delay->setSingleShot(true);
    delay->setInterval(60);
    const auto selectedRow = [=] { return tabs->currentIndex() == 0 && !previewDock->isClosed() ? table->currentIndex().row() : -1; };
    const auto updatePreview = [=, &viewModel] {
        delay->stop();
        if (selectedRow() >= 0) delay->start();
        else viewModel.previewGame(-1);
    };
    QObject::connect(delay, &QTimer::timeout, table, [=, &viewModel] { viewModel.previewGame(selectedRow()); });
    QObject::connect(table->selectionModel(), &QItemSelectionModel::currentChanged, table, updatePreview);
    QObject::connect(previewDock, &ads::CDockWidget::viewToggled, table, updatePreview);
    const auto previewWasOpen = std::make_shared<bool>(true);
    QObject::connect(tabs, &QTabWidget::currentChanged, tabs, [=, &viewModel](int tab) {
        auto* toggle = previewDock->toggleViewAction();
        if (tab == 0) {
            toggle->setEnabled(true);
            previewDock->toggleView(*previewWasOpen);
        } else if (toggle->isEnabled()) {
            *previewWasOpen = !previewDock->isClosed();
            previewDock->toggleView(false);
            toggle->setEnabled(false);
        }
        viewModel.catalog().setActive(tab == 1 || tab == 2);
        updatePreview();
    });
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::gameTableRequested, tabs, [tabs] { tabs->setCurrentIndex(0); });
    QObject::connect(table, &QTableView::activated, table, [&viewModel](const QModelIndex& row) { viewModel.openGameOnBoard(row.row()); });
    manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "jobs", QObject::tr("Jobs"), jobPanel(viewModel)));
}

void buildBoard(ads::CDockManager& manager, QMainWindow& window, ocdb::WorkspaceViewModel& workspace)
{
    using Model = ocdb::GamePreviewViewModel;
    auto& model = workspace.boardGame();
    auto& status = *window.statusBar();
    auto* file = window.menuBar()->actions().front()->menu();
    auto* save = new QAction(QObject::tr("&Save Game"), &window);
    save->setObjectName(QStringLiteral("saveBoardGame"));
    save->setShortcuts(QKeySequence::Save);
    file->insertAction(file->actions().front(), save);
    QObject::connect(save, &QAction::triggered, &workspace, &ocdb::WorkspaceViewModel::saveBoardGame);

    auto* edit = window.menuBar()->addMenu(QObject::tr("&Edit"));
    auto* undo = edit->addAction(QObject::tr("Undo"));
    auto* redo = edit->addAction(QObject::tr("Redo"));
    undo->setShortcuts(QKeySequence::Undo);
    redo->setShortcuts(QKeySequence::Redo);
    QObject::connect(undo, &QAction::triggered, &model, &Model::undo);
    QObject::connect(redo, &QAction::triggered, &model, &Model::redo);
    const auto updateEdit = [&window, &model, save, undo, redo] {
        save->setEnabled(model.modified() && !model.saving());
        undo->setEnabled(model.canUndo());
        redo->setEnabled(model.canRedo());
        const auto caption = model.editorReady() ? model.title() : QObject::tr("Board");
        window.setWindowTitle(QObject::tr("%1[*] — Homebase").arg(caption));
        window.setWindowModified(model.modified());
    };
    QObject::connect(&model, &Model::editorChanged, &window, updateEdit);
    QObject::connect(&model, &Model::gameChanged, &window, updateEdit);
    QObject::connect(&model, &Model::saveStatus, &status, [&status](const QString& message) { status.showMessage(message, 10000); });
    updateEdit();

    auto* side = new QLabel(&status);
    status.addWidget(side);
    const auto panes = ocdb::ui::makeGamePreviewPanes(model, QObject::tr("No game open"), side);
    auto* notationMenu = new QMenu(QObject::tr("&Notation View"), &window);
    notationMenu->setObjectName(QStringLiteral("notationCommands"));
    ocdb::ui::addNotationViews(panes.notation, model, *notationMenu);
    auto* analysis = new ocdb::BoardAnalysisViewModel(model, &window);
    QObject::connect(analysis, &ocdb::BoardAnalysisViewModel::saveRequested, &workspace, &ocdb::WorkspaceViewModel::saveBoardGame);
    panes.chessboard->setEvaluationWidget(ocdb::ui::makeEvaluationBar(*analysis));
    manager.setCentralWidget(dock(manager, "board", QObject::tr("Board"), panes.board));
    auto* explorerArea = manager.addDockWidget(ads::LeftDockWidgetArea,
        dock(manager, "explorer", QObject::tr("Explorer"), ocdb::ui::makeBoardExplorer(model)));
    auto* notation = new QTabWidget;
    notation->setDocumentMode(true);
    notation->addTab(panes.notation, QObject::tr("Text"));
    notation->addTab(ocdb::ui::makeBoardSurveyPane(model), QObject::tr("Survey"));
    auto* treeMenu = new QMenu(QObject::tr("Opening &Tree"), &window);
    treeMenu->setObjectName(QStringLiteral("openingTreeCommands"));
    auto* treePane = ocdb::ui::makeOpeningTreePane(workspace.openingTree(), *treeMenu);
    notation->addTab(treePane, QObject::tr("Opening Tree"));
    auto* notationArea = manager.addDockWidget(ads::RightDockWidgetArea,
        dock(manager, "notation", QObject::tr("Notation"), notation));
    auto* showTree = treeMenu->addAction(QObject::tr("Show Opening Tree"));
    showTree->setObjectName(QStringLiteral("showOpeningTree"));
    QObject::connect(showTree, &QAction::triggered, notation, [=, &manager] {
        auto* pane = manager.findDockWidget(QStringLiteral("notation"));
        pane->toggleView(true);
        pane->raise();
        notation->setCurrentWidget(treePane);
    });
    auto* annotations = new QMenu(QObject::tr("&Annotations"), &window);
    annotations->setObjectName(QStringLiteral("annotationCommands"));
    auto* lower = manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "annotations", QObject::tr("Annotations"),
        ocdb::ui::makeBoardAnnotations(model, *annotations)), notationArea);
    auto* engineMenu = new QMenu(QObject::tr("Ana&lysis"), &window);
    engineMenu->setObjectName(QStringLiteral("analysisCommands"));
    auto* analysisDock = dock(manager, "analysis", QObject::tr("Analysis"), ocdb::ui::makeBoardAnalysisPane(*analysis, *engineMenu));
    manager.addDockWidget(ads::CenterDockWidgetArea, analysisDock, lower);
    auto* syzygy = new ocdb::BoardSyzygyViewModel(model, &window);
    auto* syzygyDock = dock(manager, "syzygy", QObject::tr("Syzygy"), ocdb::ui::makeBoardSyzygyPane(*syzygy, *engineMenu, window));
    manager.addDockWidget(ads::CenterDockWidgetArea, syzygyDock, lower);
    QObject::connect(syzygyDock, &ads::CDockWidget::visibilityChanged, syzygy, &ocdb::BoardSyzygyViewModel::setActive);
    lower->setCurrentDockWidget(analysisDock);
    QObject::connect(analysis, &ocdb::BoardAnalysisViewModel::changed, analysisDock, [analysis, analysisDock, wasLive = false]() mutable {
        if (analysis->live() && !wasLive) analysisDock->raise();
        wasLive = analysis->live();
    });
    QTimer::singleShot(0, &manager, [&manager, notationArea, explorerArea] {
        const int width = manager.width();
        const int explorer = std::clamp(width / 8, 150, 280);
        const int notation = std::clamp(width * 33 / 100, 350, 750);
        sizeThreePaneLayout(manager, explorerArea, {explorer, std::max(220, width - explorer - notation), notation});
        const auto vertical = manager.splitterSizes(notationArea);
        if (vertical.size() == 2) {
            const int height = vertical[0] + vertical[1];
            manager.setSplitterSizes(notationArea, {height * 57 / 100, height * 43 / 100});
        }
    });
}

void buildPgnSource(ads::CDockManager& manager, QMainWindow& window, ocdb::WorkspaceViewModel& workspace)
{
    auto* model = new ocdb::PgnSourceViewModel(&window, &workspace.session());
    QObject::connect(&workspace, &ocdb::WorkspaceViewModel::pgnSourceRestoreRequested, model, &ocdb::PgnSourceViewModel::restoreUnsaved);
    QObject::connect(model, &ocdb::PgnSourceViewModel::recovered, window.statusBar(), [status = window.statusBar()](const QString& text) { status->showMessage(text); });
    const auto menu = [&window](const QString& title, const char* id) {
        auto* commands = new QMenu(title, &window);
        commands->setObjectName(QString::fromLatin1(id));
        return commands;
    };
    const auto panes = ocdb::ui::makePgnSourcePanes(*model, workspace, window, {*window.menuBar()->actions().front()->menu(),
        *window.menuBar()->addMenu(QObject::tr("&Edit")), *menu(QObject::tr("&Game"), "sourceGameCommands"),
        *menu(QObject::tr("&Annotations"), "sourceAnnotationCommands"), *menu(QObject::tr("&Tools"), "sourceToolCommands")});
    manager.setCentralWidget(dock(manager, "sourceText", QObject::tr("Source"), panes.source));
    auto* games = manager.addDockWidget(ads::LeftDockWidgetArea, dock(manager, "sourceGames", QObject::tr("Games"), panes.games));
    auto* board = manager.addDockWidget(ads::RightDockWidgetArea, dock(manager, "sourceBoard", QObject::tr("Board"), panes.board));
    auto* valuesDock = dock(manager, "sourceValues", QObject::tr("Tag Values"), panes.values);
    auto* lower = manager.addDockWidget(ads::BottomDockWidgetArea, valuesDock, games);
    manager.addDockWidget(ads::CenterDockWidgetArea, dock(manager, "sourceProblems", QObject::tr("Problems"), panes.problems), lower);
    lower->setCurrentDockWidget(valuesDock);
    QObject::connect(model, &ocdb::PgnSourceViewModel::changed, &manager, [&manager, model, checking = false]() mutable {
        // Show the report when a check ends.
        const bool active = model->job() == ocdb::PgnSourceViewModel::Job::checking;
        if (checking && !active && model->problems()->rowCount() > 0) {
            auto* panel = manager.findDockWidget(QStringLiteral("sourceProblems"));
            panel->toggleView(true);
            panel->raise();
        }
        checking = active;
    });
    QObject::connect(valuesDock, &ads::CDockWidget::visibilityChanged, model, &ocdb::PgnSourceViewModel::setValuesActive);
    manager.addDockWidget(ads::BottomDockWidgetArea, dock(manager, "sourceTags", QObject::tr("Tags"), panes.tags), board);
    QTimer::singleShot(0, &manager, [&manager, games, board] {
        const int width = manager.width();
        const int left = std::clamp(width * 30 / 100, 280, 640);
        const int right = std::clamp(width * 28 / 100, 270, 560);
        sizeThreePaneLayout(manager, games, {left, std::max(260, width - left - right), right});
        for (auto* side : {games, board}) {
            const auto vertical = manager.splitterSizes(side);
            if (vertical.size() != 2) continue;
            const int height = vertical[0] + vertical[1];
            manager.setSplitterSizes(side, {height * 60 / 100, height * 40 / 100});
        }
    });
}

void buildEngineTournaments(ads::CDockManager& manager, QMainWindow& window, ocdb::WorkspaceViewModel& workspace)
{
    auto* model = new ocdb::TournamentViewModel(workspace, &window);
    auto* commands = new QMenu(QObject::tr("&Tournament"), &window);
    commands->setObjectName(QStringLiteral("tournamentCommands"));
    const auto panes = ocdb::ui::makeTournamentPanes(*model, workspace, *commands);
    auto* results = dock(manager, "tournamentResults", QObject::tr("Results"), panes.results);
    auto* settings = dock(manager, "tournamentSetup", QObject::tr("Setup"), panes.setup);
    auto* standings = dock(manager, "standings", QObject::tr("Standings"), panes.standings);
    panes.setup->setMinimumWidth(panes.setup->minimumSizeHint().width());
    panes.results->setMinimumWidth(320);
    for (auto* panel : {settings, results, standings})
        panel->setMinimumSizeHintMode(ads::CDockWidget::MinimumSizeHintFromContentMinimumSize);
    manager.setCentralWidget(results);
    auto* setup = manager.addDockWidget(ads::LeftDockWidgetArea, settings);
    manager.addDockWidget(ads::RightDockWidgetArea, standings);
    QTimer::singleShot(0, &manager, [&manager, setup] {
        const int width = manager.width();
        const int left = std::clamp(width / 3, 370, 570);
        const int right = std::clamp(width / 4, 280, 430);
        sizeThreePaneLayout(manager, setup, {left, std::max(320, width - left - right), right});
    });
}

}

void ocdb::ui::buildWindow(QMainWindow& window, WorkspaceViewModel::Window kind, WorkspaceViewModel& viewModel)
{
    auto* manager = new ads::CDockManager(&window);
    window.setCentralWidget(manager);

    using Window = WorkspaceViewModel::Window;
    switch (kind) {
    case Window::Databases:
        buildDatabases(*manager, window, viewModel);
        break;
    case Window::Database:
        buildDatabase(*manager, window, viewModel);
        break;
    case Window::Board:
        buildBoard(*manager, window, viewModel);
        break;
    case Window::EngineTournaments:
        buildEngineTournaments(*manager, window, viewModel);
        break;
    case Window::OpeningBooks: {
        const auto books = makeBookPanes(&window);
        manager->setCentralWidget(dock(*manager, "bookMoves", QObject::tr("Book Moves"), books.browser));
        manager->addDockWidget(ads::RightDockWidgetArea, dock(*manager, "bookTools", QObject::tr("Book Tools"), books.tools));
        break;
    }
    case Window::PgnTools: {
        auto* model = new PgnExtractViewModel(&window);
        auto* commands = new QMenu(QObject::tr("&PGN"), &window);
        commands->setObjectName(QStringLiteral("pgnExtractCommands"));
        QObject::connect(&viewModel, &WorkspaceViewModel::pgnToolsRequested, model, &PgnExtractViewModel::addSources);
        const auto panes = makePgnExtractPanes(*model, viewModel, *commands);
        manager->setCentralWidget(dock(*manager, "pgnFiles", QObject::tr("Files"), panes.files));
        manager->addDockWidget(ads::RightDockWidgetArea, dock(*manager, "pgnOptions", QObject::tr("Options"), panes.options));
        break;
    }
    case Window::PgnSource:
        buildPgnSource(*manager, window, viewModel);
        break;
    }
    titania::styleDockManager(*manager);

    auto* viewMenu = window.menuBar()->addMenu(QObject::tr("&View"));
    viewMenu->setObjectName(QStringLiteral("dockViews"));
    const auto panels = manager->dockWidgetsMap();
    for (auto* panel : panels) {
        if (panel != manager->centralWidget()) {
            viewMenu->addAction(panel->toggleViewAction());
        }
    }
    if (kind == Window::Databases) window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("databaseCommands")));
    if (kind == Window::Board) {
        viewMenu->addSeparator();
        viewMenu->addMenu(window.findChild<QMenu*>(QStringLiteral("notationCommands")));
    }
    if (kind == Window::Database) {
        auto* games = window.menuBar()->addMenu(QObject::tr("&Games"));
        auto* open = games->addAction(QObject::tr("Open on Board"));
        auto* table = window.findChild<QTableView*>(QStringLiteral("gameTable"));
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("databaseTabs"));
        const auto refresh = [=] { open->setEnabled(tabs->currentIndex() == 0 && table->currentIndex().isValid()); };
        QObject::connect(tabs, &QTabWidget::currentChanged, open, refresh);
        QObject::connect(table->selectionModel(), &QItemSelectionModel::currentChanged, open, refresh);
        QObject::connect(table->model(), &QAbstractItemModel::modelReset, open, refresh);
        QObject::connect(open, &QAction::triggered, table, [table, &viewModel] { viewModel.openGameOnBoard(table->currentIndex().row()); });
        window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("crosstableCommands")));
        window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("ratingCommands")));
        refresh();
    } else if (kind == Window::Board) {
        auto& model = viewModel.boardGame();
        auto* game = window.menuBar()->addMenu(QObject::tr("&Game"));
        auto* first = game->addAction(QObject::tr("First"), QKeySequence(Qt::Key_Home), &model, &GamePreviewViewModel::first);
        auto* back = game->addAction(QObject::tr("Back"), QKeySequence(Qt::Key_Left), &model, &GamePreviewViewModel::previous);
        auto* next = game->addAction(QObject::tr("Next"), QKeySequence(Qt::Key_Right), &model, &GamePreviewViewModel::next);
        auto* last = game->addAction(QObject::tr("Last"), QKeySequence(Qt::Key_End), &model, &GamePreviewViewModel::last);
        auto* returnToGame = game->addAction(QObject::tr("Return to Main Line"), &model, &GamePreviewViewModel::returnToGame);
        game->addSeparator();
        auto* promote = game->addAction(QObject::tr("Promote Variation"), &model, &GamePreviewViewModel::promoteVariation);
        auto* demote = game->addAction(QObject::tr("Demote Main Line"), &model, &GamePreviewViewModel::demoteVariation);
        auto* remove = game->addAction(QObject::tr("Delete Line from Here"), &model, &GamePreviewViewModel::deleteLine);
        const auto refresh = [=, &model] {
            first->setEnabled(model.ply() > 0);
            back->setEnabled(first->isEnabled());
            next->setEnabled(model.ply() + 1 < model.moves().size());
            last->setEnabled(next->isEnabled());
            returnToGame->setEnabled(model.analyzing());
            promote->setEnabled(model.canPromote());
            demote->setEnabled(model.canDemote());
            remove->setEnabled(model.editorReady() && model.ply() > 0 && !model.saving());
        };
        QObject::connect(&model, &GamePreviewViewModel::gameChanged, game, refresh);
        QObject::connect(&model, &GamePreviewViewModel::positionChanged, game, refresh);
        QObject::connect(&model, &GamePreviewViewModel::editorChanged, game, refresh);
        window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("annotationCommands")));
        window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("analysisCommands")));
        window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("openingTreeCommands")));
        refresh();
    } else if (kind == Window::EngineTournaments) {
        window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("tournamentCommands")));
    } else if (kind == Window::PgnTools) {
        window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("pgnExtractCommands")));
    } else if (kind == Window::PgnSource) {
        window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("sourceGameCommands")));
        window.menuBar()->addMenu(window.findChild<QMenu*>(QStringLiteral("sourceAnnotationCommands")));
    }
}
