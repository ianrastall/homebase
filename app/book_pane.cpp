#include "book_pane.hpp"

#include <ocdb/book_view_model.hpp>
#include <ocdb/game_preview_view_model.hpp>
#include <ocdb/polyglot_process.hpp>
#include <ocdb/tool_locations.hpp>

#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QTableView>
#include <QVBoxLayout>

#include <memory>
#include <numeric>

namespace {

struct State {
    QString path;
    QString fen;
    QStringList back;
    bool querying = false;
    bool building = false;
};

void showBookMoves(QStandardItemModel& rows, const QList<ocdb::BookMoveRow>& moves, bool showLearn)
{
    rows.removeRows(0, rows.rowCount());
    const QLocale locale;
    const auto total = std::accumulate(moves.begin(), moves.end(), quint64{0},
        [](quint64 value, const ocdb::BookMoveRow& move) { return value + move.weight; });
    for (const auto& move : moves) {
        auto* item = new QStandardItem(move.san);
        item->setData(move.nextFen, Qt::UserRole);
        const auto share = total == 0 ? QString{} : locale.toString(100.0 * move.weight / static_cast<double>(total), 'f', 1) + '%';
        QList row{item, new QStandardItem(locale.toString(move.weight)), new QStandardItem(share)};
        if (showLearn) row.push_back(new QStandardItem(locale.toString(move.learn)));
        rows.appendRow(row);
    }
}

QPushButton* addButton(QBoxLayout& layout, const QString& text)
{
    auto* button = new QPushButton(text);
    layout.addWidget(button);
    return button;
}

QString outputPath(QWidget* parent, const QString& title, const QString& filter, const QString& suffix)
{
    QFileDialog dialog(parent, title, {}, filter);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(suffix);
    dialog.setOption(QFileDialog::DontConfirmOverwrite);
    return dialog.exec() == QDialog::Accepted ? dialog.selectedFiles().value(0) : QString{};
}

}

ocdb::ui::BookPanes ocdb::ui::makeBookPanes(QWidget* owner)
{
    auto* browser = new QWidget;
    auto* tools = new QWidget;
    auto* viewModel = new BookViewModel(owner);
    auto* process = new services::PolyglotProcess(owner);
    const auto state = std::make_shared<State>();

    auto* browserLayout = new QVBoxLayout(browser);
    auto* bookLine = new QHBoxLayout;
    auto* open = addButton(*bookLine, QObject::tr("Open Book…"));
    auto* name = new QLabel(QObject::tr("Open a Polyglot .bin book"));
    name->setWordWrap(true);
    bookLine->addWidget(name, 1);
    browserLayout->addLayout(bookLine);

    auto* position = new QHBoxLayout;
    auto* back = addButton(*position, QObject::tr("Back"));
    auto* start = addButton(*position, QObject::tr("Start Position"));
    auto* fen = new QLineEdit;
    fen->setPlaceholderText(QObject::tr("Paste a position FEN"));
    fen->setAccessibleName(QObject::tr("Position FEN"));
    position->addWidget(fen, 1);
    auto* go = addButton(*position, QObject::tr("Go to FEN"));
    browserLayout->addLayout(position);

    auto* table = new QTableView;
    auto* rows = new QStandardItemModel(table);
    rows->setHorizontalHeaderLabels({QObject::tr("Move"), QObject::tr("Weight"), QObject::tr("Share"), QObject::tr("Learn")});
    table->setModel(rows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    browserLayout->addWidget(table, 1);
    auto* details = new QLabel;
    details->setWordWrap(true);
    browserLayout->addWidget(details);

    auto* toolLayout = new QVBoxLayout(tools);
    auto* form = new QFormLayout;
    auto* executable = new QLineEdit;
    executable->setPlaceholderText(QObject::tr("Path to polyglot.exe"));
    const auto bundle = services::bundledToolsDirectory().filePath(QStringLiteral("polyglot.exe"));
    const auto defaultTool = QFileInfo::exists(bundle) ? bundle : QStandardPaths::findExecutable(QStringLiteral("polyglot.exe"));
    executable->setText(QSettings().value(QStringLiteral("tools/polyglot"), defaultTool).toString());
    auto* program = new QHBoxLayout;
    program->addWidget(executable, 1);
    auto* pickTool = addButton(*program, QObject::tr("Browse…"));
    form->addRow(QObject::tr("Polyglot"), program);
    auto* depth = new QSpinBox;
    depth->setRange(1, 100);
    depth->setValue(20);
    form->addRow(QObject::tr("Book depth (plies)"), depth);
    auto* surveyDepth = new QSpinBox;
    surveyDepth->setRange(1, 40);
    surveyDepth->setValue(12);
    form->addRow(QObject::tr("Survey depth (plies)"), surveyDepth);
    toolLayout->addLayout(form);
    auto* build = new QPushButton(QObject::tr("Make Book from PGN…"));
    auto* survey = new QPushButton(QObject::tr("Export PGN Survey…"));
    auto* cancel = new QPushButton(QObject::tr("Cancel"));
    toolLayout->addWidget(build);
    toolLayout->addWidget(survey);
    toolLayout->addWidget(cancel);
    auto* log = new QPlainTextEdit;
    log->setReadOnly(true);
    log->setMaximumBlockCount(300);
    log->setPlaceholderText(QObject::tr("Polyglot output"));
    toolLayout->addWidget(log, 1);

    const auto refresh = [=] {
        const bool idle = !state->querying && !state->building;
        const bool ready = idle && !state->path.isEmpty();
        open->setEnabled(idle);
        back->setEnabled(ready && !state->back.isEmpty());
        start->setEnabled(ready);
        go->setEnabled(ready);
        fen->setEnabled(ready);
        table->setEnabled(ready);
        survey->setEnabled(ready && rows->rowCount() != 0);
        build->setEnabled(idle);
        cancel->setEnabled(!idle);
    };
    const auto openBook = [=](const QString& file) {
        if (!file.isEmpty()) {
            viewModel->lookup(file, {});
        }
    };
    const auto jump = [=](const QString& next) {
        if (!state->path.isEmpty()) {
            state->back.push_back(state->fen);
            viewModel->lookup(state->path, next);
        }
    };
    QObject::connect(open, &QPushButton::clicked, browser, [=] {
        openBook(QFileDialog::getOpenFileName(owner, QObject::tr("Open Polyglot Book"), {}, QObject::tr("Polyglot books (*.bin)")));
    });
    QObject::connect(back, &QPushButton::clicked, browser, [=] {
        if (!state->back.isEmpty()) {
            viewModel->lookup(state->path, state->back.takeLast());
        }
    });
    QObject::connect(start, &QPushButton::clicked, browser, [=] { jump({}); });
    QObject::connect(go, &QPushButton::clicked, browser, [=] { jump(fen->text().trimmed()); });
    QObject::connect(fen, &QLineEdit::returnPressed, go, &QPushButton::click);
    QObject::connect(table, &QTableView::activated, browser, [=](const QModelIndex& index) {
        jump(rows->index(index.row(), 0).data(Qt::UserRole).toString());
    });
    QObject::connect(viewModel, &BookViewModel::busyChanged, browser, [=](bool busy) {
        state->querying = busy;
        refresh();
    });
    QObject::connect(viewModel, &BookViewModel::positionReady, browser,
        [=](const QString& path, const QString& current, quint64 entries, const QList<BookMoveRow>& moves) {
            if (path != state->path) {
                state->back.clear();
            }
            state->path = path;
            state->fen = current;
            name->setText(QFileInfo(path).fileName());
            name->setToolTip(path);
            fen->setText(current);
            const QLocale locale;
            showBookMoves(*rows, moves, true);
            details->setText(moves.isEmpty() ? QObject::tr("No book moves for this position. %1 book entries.").arg(locale.toString(entries))
                : QObject::tr("%1 moves from this position · %2 book entries").arg(locale.toString(moves.size()), locale.toString(entries)));
            refresh();
        });
    QObject::connect(viewModel, &BookViewModel::finished, browser, [=](bool, const QString& text) { details->setText(text); });

    QObject::connect(pickTool, &QPushButton::clicked, tools, [=] {
        const auto file = QFileDialog::getOpenFileName(owner, QObject::tr("Choose Polyglot"), executable->text(),
            QObject::tr("Windows executables (*.exe)"));
        if (!file.isEmpty()) {
            executable->setText(file);
            QSettings().setValue(QStringLiteral("tools/polyglot"), file);
        }
    });
    QObject::connect(build, &QPushButton::clicked, tools, [=] {
        if (!QFileInfo(executable->text()).isFile()) {
            pickTool->click();
            if (!QFileInfo(executable->text()).isFile()) {
                return;
            }
        }
        const auto file = QFileDialog::getOpenFileName(owner, QObject::tr("Choose Source PGN"), {}, QObject::tr("PGN files (*.pgn)"));
        if (file.isEmpty()) {
            return;
        }
        const auto target = outputPath(owner, QObject::tr("Save Opening Book"), QObject::tr("Polyglot books (*.bin)"), QStringLiteral("bin"));
        if (!target.isEmpty()) {
            QSettings().setValue(QStringLiteral("tools/polyglot"), executable->text());
            log->clear();
            details->setText(QObject::tr("Building the opening book…"));
            process->build(executable->text(), file, target, depth->value());
        }
    });
    QObject::connect(process, &services::PolyglotProcess::busyChanged, tools, [=](bool busy) {
        state->building = busy;
        refresh();
    });
    QObject::connect(process, &services::PolyglotProcess::outputReady, log, &QPlainTextEdit::insertPlainText);
    QObject::connect(process, &services::PolyglotProcess::finished, tools, [=](bool ok, const QString& message, const QString& file) {
        log->appendPlainText(message);
        details->setText(message);
        if (ok) {
            openBook(file);
        }
    });
    QObject::connect(survey, &QPushButton::clicked, tools, [=] {
        const auto target = outputPath(owner, QObject::tr("Export PGN Survey"), QObject::tr("PGN files (*.pgn)"), QStringLiteral("pgn"));
        if (!target.isEmpty()) {
            details->setText(QObject::tr("Exporting the survey from the displayed position…"));
            viewModel->exportSurvey(state->path, state->fen, target, static_cast<unsigned>(surveyDepth->value()));
        }
    });
    QObject::connect(cancel, &QPushButton::clicked, tools, [=] {
        if (state->building) {
            process->cancel();
        } else {
            viewModel->cancel();
        }
    });
    refresh();
    return {browser, tools};
}

QWidget* ocdb::ui::makeBoardSurveyPane(GamePreviewViewModel& game)
{
    struct SurveyState {
        QString path;
        QString fen;
        bool busy = false;
        bool exporting = false;
    };
    auto* pane = new QWidget;
    pane->setObjectName(QStringLiteral("boardSurvey"));
    auto* book = new BookViewModel(pane);
    const auto state = std::make_shared<SurveyState>();
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(12, 12, 12, 12);
    auto* commands = new QHBoxLayout;
    auto* open = addButton(*commands, QObject::tr("Open Book…"));
    auto* useBoard = addButton(*commands, QObject::tr("Use Board Position"));
    commands->addStretch();
    layout->addLayout(commands);
    auto* position = new QLabel(pane);
    position->setTextFormat(Qt::PlainText);
    position->setWordWrap(true);
    layout->addWidget(position);

    auto* table = new QTableView(pane);
    auto* rows = new QStandardItemModel(table);
    rows->setHorizontalHeaderLabels({QObject::tr("Move"), QObject::tr("Weight"), QObject::tr("Share")});
    table->setModel(rows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    layout->addWidget(table, 1);

    auto* exportLine = new QHBoxLayout;
    auto* depth = new QSpinBox(pane);
    depth->setRange(1, 40);
    depth->setValue(12);
    auto* depthLabel = new QLabel(QObject::tr("Depth (plies)"), pane);
    depthLabel->setBuddy(depth);
    exportLine->addWidget(depthLabel);
    exportLine->addWidget(depth);
    auto* save = addButton(*exportLine, QObject::tr("Export PGN Survey…"));
    auto* cancel = addButton(*exportLine, QObject::tr("Cancel Export"));
    exportLine->addStretch();
    layout->addLayout(exportLine);
    auto* message = new QLabel(QObject::tr("Open a Polyglot book to survey the current position."), pane);
    message->setTextFormat(Qt::PlainText);
    message->setWordWrap(true);
    layout->addWidget(message);

    const auto refresh = [=, &game] {
        const bool supported = game.position() && !game.chess960();
        const bool available = supported && !state->busy;
        open->setEnabled(available);
        open->setToolTip(game.chess960() ? QObject::tr("Polyglot surveys support standard chess.") : QString{});
        useBoard->setEnabled(available && !state->path.isEmpty());
        save->setEnabled(!state->busy && rows->rowCount() != 0);
        cancel->setEnabled(state->exporting && state->busy);
    };
    const auto lookup = [=, &game](const QString& path) {
        if (path.isEmpty() || !game.position() || game.chess960()) return;
        state->path = path;
        state->fen = QString::fromLatin1(game.position()->fen);
        position->setText(QObject::tr("%1 · %2").arg(QFileInfo(path).fileName(), game.moves().at(game.ply())));
        rows->removeRows(0, rows->rowCount());
        message->setText(QObject::tr("Reading book moves…"));
        book->lookup(path, state->fen);
    };
    QObject::connect(open, &QPushButton::clicked, pane, [=] {
        lookup(QFileDialog::getOpenFileName(pane, QObject::tr("Open Polyglot Book"), {}, QObject::tr("Polyglot books (*.bin)")));
    });
    QObject::connect(useBoard, &QPushButton::clicked, pane, [=] { lookup(state->path); });
    QObject::connect(&game, &GamePreviewViewModel::gameChanged, pane, refresh);
    QObject::connect(book, &BookViewModel::busyChanged, pane, [=](bool busy) {
        state->busy = busy;
        if (!busy) state->exporting = false;
        refresh();
    });
    QObject::connect(book, &BookViewModel::positionReady, pane,
        [=](const QString&, const QString&, quint64, const QList<BookMoveRow>& moves) {
            showBookMoves(*rows, moves, false);
            message->setText(moves.isEmpty() ? QObject::tr("No book moves for this position.") : QString{});
            refresh();
        });
    QObject::connect(book, &BookViewModel::finished, message, [=](bool, const QString& text) { message->setText(text); });
    QObject::connect(save, &QPushButton::clicked, pane, [=] {
        const auto file = outputPath(pane, QObject::tr("Export PGN Survey"), QObject::tr("PGN files (*.pgn)"), QStringLiteral("pgn"));
        if (file.isEmpty()) return;
        state->exporting = true;
        message->setText(QObject::tr("Exporting the PGN survey…"));
        book->exportSurvey(state->path, state->fen, file, static_cast<unsigned>(depth->value()));
    });
    QObject::connect(cancel, &QPushButton::clicked, book, &BookViewModel::cancel);
    refresh();
    return pane;
}
