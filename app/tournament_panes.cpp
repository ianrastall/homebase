#include "tournament_panes.hpp"

#include <ocdb/tournament_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTextCursor>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace {

QToolButton* button(QWidget* parent, QHBoxLayout& layout, QAction* action)
{
    auto* control = new QToolButton(parent);
    control->setToolButtonStyle(Qt::ToolButtonTextOnly);
    control->setDefaultAction(action);
    layout.addWidget(control);
    return control;
}

QTableView* tournamentTable(QAbstractItemModel* model, QWidget* parent)
{
    auto* table = new QTableView(parent);
    table->setModel(model);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setResizeContentsPrecision(40);
    return table;
}

}

ocdb::ui::TournamentPanes ocdb::ui::makeTournamentPanes(TournamentViewModel& model, WorkspaceViewModel& workspace, QMenu& commands)
{
    const auto current = model.setup();
    auto* setup = new QWidget;
    setup->setObjectName(QStringLiteral("tournamentSetup"));
    auto* settings = new QVBoxLayout(setup);
    settings->setContentsMargins(12, 12, 12, 12);
    auto* engines = new QTableWidget(0, 2, setup);
    engines->setObjectName(QStringLiteral("tournamentEngines"));
    engines->setHorizontalHeaderLabels({QObject::tr("Engine"), QObject::tr("Executable")});
    engines->setSelectionBehavior(QAbstractItemView::SelectRows);
    engines->setSelectionMode(QAbstractItemView::SingleSelection);
    engines->setAlternatingRowColors(true);
    engines->verticalHeader()->hide();
    engines->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    engines->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    engines->setMinimumHeight(180);
    settings->addWidget(engines, 1);
    const auto addRow = [engines](const services::TournamentEngine& engine) {
        const int row = engines->rowCount();
        engines->insertRow(row);
        engines->setItem(row, 0, new QTableWidgetItem(engine.name));
        auto* path = new QTableWidgetItem(engine.executable);
        path->setFlags(path->flags() & ~Qt::ItemIsEditable);
        path->setToolTip(engine.executable);
        engines->setItem(row, 1, path);
    };
    for (const auto& engine : current.engines) addRow(engine);

    auto* engineButtons = new QHBoxLayout;
    settings->addLayout(engineButtons);
    auto* add = commands.addAction(QObject::tr("Add Engine…"));
    auto* change = commands.addAction(QObject::tr("Change Executable…"));
    auto* remove = commands.addAction(QObject::tr("Remove Engine"));
    button(setup, *engineButtons, add);
    button(setup, *engineButtons, change);
    button(setup, *engineButtons, remove);
    engineButtons->addStretch();
    commands.addSeparator();

    auto* form = new QFormLayout;
    settings->addLayout(form);
    const auto clock = [=](const QString& label, const QString& name, int minimum, int milliseconds) {
        auto* control = new QDoubleSpinBox(setup);
        control->setObjectName(name);
        control->setDecimals(3);
        control->setRange(minimum / 1000.0, 3600);
        control->setValue(milliseconds / 1000.0);
        control->setSuffix(QObject::tr(" s"));
        form->addRow(label, control);
        return control;
    };
    auto* base = clock(QObject::tr("Time per side"), QStringLiteral("tournamentBaseTime"), 100, current.baseMilliseconds);
    auto* increment = clock(QObject::tr("Increment per move"), QStringLiteral("tournamentIncrement"), 0, current.incrementMilliseconds);
    auto* rounds = new QSpinBox(setup);
    rounds->setObjectName(QStringLiteral("tournamentRounds"));
    rounds->setRange(1, 1000);
    rounds->setValue(current.rounds);
    rounds->setToolTip(QObject::tr("Each pairing plays two games per round, one with each color."));
    form->addRow(QObject::tr("Rounds per pairing"), rounds);
    auto* concurrency = new QSpinBox(setup);
    concurrency->setObjectName(QStringLiteral("tournamentConcurrency"));
    concurrency->setRange(1, 16);
    concurrency->setValue(current.concurrency);
    form->addRow(QObject::tr("Concurrent games"), concurrency);
    auto* totalGames = new QLabel(setup);
    form->addRow(QObject::tr("Scheduled games"), totalGames);

    auto* runButtons = new QHBoxLayout;
    settings->addLayout(runButtons);
    auto* start = commands.addAction(QObject::tr("Start Tournament"));
    start->setObjectName(QStringLiteral("startTournament"));
    auto* stop = commands.addAction(QObject::tr("Stop Tournament"));
    stop->setObjectName(QStringLiteral("stopTournament"));
    button(setup, *runButtons, start);
    button(setup, *runButtons, stop);
    runButtons->addStretch();

    auto* results = new QWidget;
    auto* resultsLayout = new QVBoxLayout(results);
    resultsLayout->setContentsMargins(12, 12, 12, 12);
    auto* state = new QLabel(results);
    state->setObjectName(QStringLiteral("tournamentStatus"));
    state->setTextFormat(Qt::PlainText);
    state->setWordWrap(true);
    resultsLayout->addWidget(state);
    auto* progress = new QProgressBar(results);
    progress->setObjectName(QStringLiteral("tournamentProgress"));
    progress->setFormat(QObject::tr("%v of %m games"));
    resultsLayout->addWidget(progress);
    auto* tabs = new QTabWidget(results);
    tabs->setDocumentMode(true);
    auto* games = tournamentTable(model.results(), tabs);
    games->setObjectName(QStringLiteral("tournamentResults"));
    games->horizontalHeader()->setStretchLastSection(true);
    tabs->addTab(games, QObject::tr("Games"));
    auto* log = new QPlainTextEdit(tabs);
    log->setReadOnly(true);
    log->setMaximumBlockCount(500);
    log->setAccessibleName(QObject::tr("Fastchess log"));
    tabs->addTab(log, QObject::tr("Log"));
    resultsLayout->addWidget(tabs, 1);
    auto* resultButtons = new QHBoxLayout;
    resultsLayout->addLayout(resultButtons);
    commands.addSeparator();
    auto* clipbase = commands.addAction(QObject::tr("Open Clipbase"));
    auto* folder = commands.addAction(QObject::tr("Open Run Folder"));
    button(results, *resultButtons, clipbase);
    button(results, *resultButtons, folder);
    resultButtons->addStretch();
    auto* standings = tournamentTable(model.standings(), nullptr);
    standings->setObjectName(QStringLiteral("tournamentStandings"));
    standings->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    standings->setMinimumWidth(260);

    const auto refresh = [=, &model] {
        engines->setEnabled(!model.running());
        base->setEnabled(!model.running());
        increment->setEnabled(!model.running());
        rounds->setEnabled(!model.running());
        concurrency->setEnabled(!model.running());
        add->setEnabled(!model.running() && engines->rowCount() < 16);
        change->setEnabled(!model.running() && engines->currentRow() >= 0);
        remove->setEnabled(change->isEnabled());
        start->setEnabled(!model.running() && engines->rowCount() >= 2);
        stop->setEnabled(model.running() && !model.stopping());
        clipbase->setEnabled(model.imported() > 0);
        folder->setEnabled(!model.runDirectory().isEmpty());
        totalGames->setText(QLocale().toString(engines->rowCount() * (engines->rowCount() - 1) * rounds->value()));
        QString message = model.status();
        if (model.total() > 0) message += QObject::tr(" · %1 imported into Clipbase").arg(model.imported());
        if (!model.importError().isEmpty()) message += u'\n' + model.importError();
        state->setText(message);
        progress->setVisible(model.total() > 0);
        if (model.total() > 0) {
            progress->setRange(0, model.total());
            progress->setValue(model.completed());
        }
    };
    QObject::connect(&model, &TournamentViewModel::changed, setup, refresh);
    QObject::connect(&model, &TournamentViewModel::started, log, &QPlainTextEdit::clear);
    QObject::connect(&model, &TournamentViewModel::logText, log, [log](const QString& text) {
        log->moveCursor(QTextCursor::End);
        log->insertPlainText(text);
    });
    QObject::connect(engines, &QTableWidget::currentCellChanged, setup, refresh);
    QObject::connect(rounds, &QSpinBox::valueChanged, setup, refresh);
    QObject::connect(add, &QAction::triggered, setup, [=] {
        const auto path = QFileDialog::getOpenFileName(setup, QObject::tr("Add UCI Engine"), {}, QObject::tr("Executables (*.exe)"));
        if (path.isEmpty()) return;
        const auto baseName = QFileInfo(path).completeBaseName();
        auto name = baseName;
        for (int suffix = 2; !engines->findItems(name, Qt::MatchExactly).isEmpty(); ++suffix) name = QObject::tr("%1 %2").arg(baseName).arg(suffix);
        addRow({name, path});
        engines->selectRow(engines->rowCount() - 1);
        refresh();
    });
    QObject::connect(change, &QAction::triggered, setup, [=] {
        const int row = engines->currentRow();
        if (row < 0) return;
        auto* item = engines->item(row, 1);
        const auto path = QFileDialog::getOpenFileName(setup, QObject::tr("Change UCI Engine Executable"), item->text(),
            QObject::tr("Executables (*.exe)"));
        if (path.isEmpty()) return;
        item->setText(path);
        item->setToolTip(path);
    });
    QObject::connect(remove, &QAction::triggered, setup, [=] { engines->removeRow(engines->currentRow()); refresh(); });
    QObject::connect(start, &QAction::triggered, setup, [=, &model] {
        services::TournamentSetup next;
        next.baseMilliseconds = qRound(base->value() * 1000);
        next.incrementMilliseconds = qRound(increment->value() * 1000);
        next.rounds = rounds->value();
        next.concurrency = concurrency->value();
        for (int i = 0; i < engines->rowCount(); ++i) next.engines.append({engines->item(i, 0)->text(), engines->item(i, 1)->text()});
        model.start(std::move(next));
    });
    QObject::connect(stop, &QAction::triggered, &model, &TournamentViewModel::stop);
    QObject::connect(clipbase, &QAction::triggered, &workspace, &WorkspaceViewModel::showClipbase);
    QObject::connect(folder, &QAction::triggered, results, [&model] { QDesktopServices::openUrl(QUrl::fromLocalFile(model.runDirectory())); });
    refresh();
    return {setup, results, standings};
}
