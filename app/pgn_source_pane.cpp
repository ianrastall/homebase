#include "pgn_source_pane.hpp"

#include "board_annotations.hpp"
#include "chessboard_widget.hpp"
#include "game_preview_pane.hpp"

#include <ocdb/pgn_source_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <titania/theme.hpp>

#include <QAbstractItemModel>
#include <QActionGroup>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QSyntaxHighlighter>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace {

using ocdb::PgnSourceViewModel;
using Job = PgnSourceViewModel::Job;

// Colors one line at a time. The block state holds the variation depth and whether a comment is open.
class PgnHighlighter final : public QSyntaxHighlighter {
public:
    PgnHighlighter(QTextDocument* document, const QPalette& palette) : QSyntaxHighlighter(document)
    {
        tagName_.setForeground(palette.brush(QPalette::PlaceholderText));
        tagValue_.setForeground(palette.brush(QPalette::Link));
        comment_.setForeground(QColor::fromRgba(titania::colors::success));
        symbol_.setForeground(QColor::fromRgba(titania::colors::warning));
        quiet_.setForeground(palette.brush(QPalette::PlaceholderText));
        result_.setFontWeight(QFont::DemiBold);
    }

protected:
    void highlightBlock(const QString& text) override
    {
        const int before = std::max(0, previousBlockState());
        bool comment = (before & 1) != 0;
        int depth = before >> 1;
        const auto finish = [&] { setCurrentBlockState((std::min(depth, 1 << 20) << 1) | (comment ? 1 : 0)); };
        if (!comment) {
            const auto first = std::ranges::find_if_not(text, [](QChar c) { return c.isSpace(); });
            if (first != text.end() && *first == u'[') {
                depth = 0; // A tag begins a game, whatever came before it.
                highlightTag(text, static_cast<int>(first - text.begin()));
                finish();
                return;
            }
            if (text.startsWith(u'%')) {
                setFormat(0, static_cast<int>(text.size()), quiet_);
                finish();
                return;
            }
        }
        const int size = static_cast<int>(text.size());
        for (int i = 0; i < size;) {
            if (comment) {
                const auto close = static_cast<int>(text.indexOf(u'}', i));
                const int end = close < 0 ? size : close + 1;
                setFormat(i, end - i, comment_);
                comment = close < 0;
                i = end;
                continue;
            }
            const auto c = text.at(i);
            const int begin = i;
            if (c == u'{') {
                comment = true;
            } else if (c == u';') {
                setFormat(i, size - i, comment_);
                break;
            } else if (c == u'(' || c == u')') {
                depth = std::max(0, depth + (c == u'(' ? 1 : -1));
                setFormat(i++, 1, quiet_);
            } else if (c == u'$' || c == u'!' || c == u'?') {
                for (++i; i < size && (c == u'$' ? text.at(i).isDigit() : text.at(i) == u'!' || text.at(i) == u'?');) ++i;
                setFormat(begin, i - begin, symbol_);
            } else if (c.isSpace() || c == u'.') {
                ++i;
            } else {
                while (i < size && !text.at(i).isSpace() && !QStringView(u"{};()$!?.").contains(text.at(i))) ++i;
                if (i == begin) ++i;
                const auto word = QStringView(text).mid(begin, i - begin);
                if (word == u"1-0" || word == u"0-1" || word == u"1/2-1/2" || word == u"*") setFormat(begin, i - begin, result_);
                else if (depth > 0 || std::ranges::all_of(word, [](QChar digit) { return digit.isDigit(); })) setFormat(begin, i - begin, quiet_);
            }
        }
        finish();
    }

private:
    void highlightTag(const QString& text, int begin)
    {
        const auto open = static_cast<int>(text.indexOf(u'"', begin));
        const auto close = static_cast<int>(text.lastIndexOf(u'"'));
        setFormat(begin, static_cast<int>(text.size()) - begin, tagName_);
        if (open >= 0 && close > open + 1) setFormat(open + 1, close - open - 1, tagValue_);
    }

    QTextCharFormat tagName_;
    QTextCharFormat tagValue_;
    QTextCharFormat comment_;
    QTextCharFormat symbol_;
    QTextCharFormat quiet_;
    QTextCharFormat result_;
};

class SourceEditor final : public QPlainTextEdit {
public:
    using QPlainTextEdit::QPlainTextEdit;

protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        // Shift+Enter would insert a line separator, which is not a line break in a PGN file.
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && event->modifiers().testFlag(Qt::ShiftModifier)) {
            QKeyEvent plain(event->type(), event->key(), Qt::NoModifier, QStringLiteral("\r"));
            QPlainTextEdit::keyPressEvent(&plain);
            return;
        }
        QPlainTextEdit::keyPressEvent(event);
    }
};

QWidget* pane(QVBoxLayout*& layout)
{
    auto* widget = new QWidget;
    layout = new QVBoxLayout(widget);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);
    return widget;
}

QLabel* textLabel(QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

QToolButton* commandButton(QWidget* parent, QAction* action)
{
    auto* button = new QToolButton(parent);
    button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    button->setDefaultAction(action);
    return button;
}

QTableView* table(QWidget* parent, QAbstractItemModel* model, const char* id, const QString& name)
{
    auto* view = new QTableView(parent);
    view->setObjectName(QString::fromLatin1(id));
    view->setAccessibleName(name);
    view->setModel(model);
    view->setAlternatingRowColors(true);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setWordWrap(false);
    // Rows of one fixed height keep millions of them cheap.
    view->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    view->verticalHeader()->hide();
    view->horizontalHeader()->setHighlightSections(false);
    return view;
}

void rememberFile(const QString& path)
{
    QSettings settings;
    const auto key = QStringLiteral("pgnSource/recent");
    auto recent = settings.value(key).toStringList();
    recent.removeIf([&](const QString& entry) { return entry.compare(path, Qt::CaseInsensitive) == 0; });
    recent.prepend(path);
    settings.setValue(key, recent.mid(0, 10));
}

QWidget* makeGames(PgnSourceViewModel& model, QAction* previousGame, QAction* nextGame, QAction* find)
{
    QVBoxLayout* layout = nullptr;
    auto* widget = pane(layout);
    auto* filter = new QLineEdit(widget);
    filter->setObjectName(QStringLiteral("sourceFilter"));
    filter->setAccessibleName(QObject::tr("Find games"));
    filter->setPlaceholderText(QObject::tr("Find games"));
    filter->setToolTip(QObject::tr("Shows games with every word in a player, event, site, date, round, rating, result or ECO"));
    filter->setClearButtonEnabled(true);
    layout->addWidget(filter);

    auto* scope = new QWidget(widget);
    auto* scopeLayout = new QHBoxLayout(scope);
    scopeLayout->setContentsMargins(0, 0, 0, 0);
    auto* scopeText = textLabel(scope);
    auto* showAll = new QToolButton(scope);
    showAll->setText(QObject::tr("Show All Games"));
    scopeLayout->addWidget(scopeText, 1);
    scopeLayout->addWidget(showAll);
    layout->addWidget(scope);

    auto* games = table(widget, model.games(), "sourceGames", QObject::tr("Games"));
    auto* header = games->horizontalHeader();
    const int character = header->fontMetrics().horizontalAdvance(u'0');
    constexpr std::array widths{10, 22, 9, 22, 9, 8, 11, 7, 24, 18, 6};
    for (int column = 0; column < static_cast<int>(widths.size()); ++column) {
        const auto title = model.games()->headerData(column, Qt::Horizontal).toString();
        header->resizeSection(column, std::max(widths[static_cast<std::size_t>(column)] * character, header->fontMetrics().horizontalAdvance(title) + 28));
    }
    header->setSectionsMovable(true);
    header->setSectionsClickable(true);
    header->setSortIndicator(0, Qt::AscendingOrder);
    header->setSortIndicatorShown(true);
    layout->addWidget(games, 1);
    auto* count = textLabel(widget);
    layout->addWidget(count);

    auto* typing = new QTimer(filter);
    typing->setSingleShot(true);
    typing->setInterval(250);
    QObject::connect(filter, &QLineEdit::textChanged, typing, qOverload<>(&QTimer::start));
    QObject::connect(filter, &QLineEdit::returnPressed, typing, [typing] { typing->start(0); });
    QObject::connect(typing, &QTimer::timeout, &model, [&model, filter] { model.setFilter(filter->text()); });
    QObject::connect(find, &QAction::triggered, filter, [filter] {
        filter->setFocus(Qt::ShortcutFocusReason);
        filter->selectAll();
    });
    QObject::connect(showAll, &QToolButton::clicked, &model, &PgnSourceViewModel::clearValueFilter);
    QObject::connect(header, &QHeaderView::sectionClicked, &model, [&model, header, sorted = 0, descending = false](int column) mutable {
        descending = column == sorted && !descending;
        sorted = column;
        header->setSortIndicator(column, descending ? Qt::DescendingOrder : Qt::AscendingOrder);
        model.setSort(column == 0 && !descending ? -1 : column, descending);
    });

    const auto selecting = std::make_shared<bool>(false);
    const auto refresh = [=, &model] {
        count->setText(model.listText());
        scope->setVisible(!model.valueFilter().isEmpty());
        scopeText->setText(QObject::tr("Only games with “%1”").arg(model.valueFilter().left(200)));
        const int row = model.currentRow();
        if (games->currentIndex().row() != row) {
            *selecting = true;
            if (row < 0) games->selectionModel()->clear();
            else games->setCurrentIndex(model.games()->index(row, std::max(0, games->currentIndex().column())));
            *selecting = false;
        }
        previousGame->setEnabled(row > 0);
        nextGame->setEnabled(row + 1 < model.games()->rowCount());
    };
    QObject::connect(games->selectionModel(), &QItemSelectionModel::currentRowChanged, &model, [&model, selecting](const QModelIndex& index) {
        if (!*selecting && index.isValid()) model.openRow(index.row());
    });
    QObject::connect(&model, &PgnSourceViewModel::listChanged, games, refresh);
    QObject::connect(&model, &PgnSourceViewModel::changed, games, refresh);
    QObject::connect(&model, &PgnSourceViewModel::changed, filter, [&model, filter, typing, path = QString{}]() mutable {
        if (model.path() == path) return;
        path = model.path();
        filter->clear(); // Another file starts with all of its games.
        typing->stop();
    });
    QObject::connect(previousGame, &QAction::triggered, &model, [&model] { model.openRow(model.currentRow() - 1); });
    QObject::connect(nextGame, &QAction::triggered, &model, [&model] { model.openRow(model.currentRow() + 1); });
    refresh();
    return widget;
}

QWidget* makeSource(PgnSourceViewModel& model, QAction* undo, QAction* redo, QAction* goToProblem)
{
    QVBoxLayout* layout = nullptr;
    auto* widget = pane(layout);
    auto* strip = new QWidget(widget);
    auto* stripLayout = new QHBoxLayout(strip);
    stripLayout->setContentsMargins(0, 0, 0, 0);
    auto* problem = textLabel(strip);
    problem->setObjectName(QStringLiteral("sourceProblem"));
    stripLayout->addWidget(problem, 1);
    stripLayout->addWidget(commandButton(strip, goToProblem));
    layout->addWidget(strip);

    auto* editor = new SourceEditor(widget);
    editor->setObjectName(QStringLiteral("sourceEditor"));
    editor->setAccessibleName(QObject::tr("Game source"));
    editor->setPlaceholderText(QObject::tr("Open a PGN file to edit its games"));
    editor->setTabChangesFocus(true);
    auto* document = model.document();
    document->setDefaultFont(ocdb::ui::notationFont(editor->font()));
    document->setDocumentLayout(new QPlainTextDocumentLayout(document));
    editor->setDocument(document);
    editor->setFont(document->defaultFont());
    new PgnHighlighter(document, editor->palette());
    layout->addWidget(editor, 1);

    const auto mark = [&model, editor] {
        QList<QTextEdit::ExtraSelection> marks;
        if (const int at = model.problemPosition(); at >= 0) {
            QTextEdit::ExtraSelection selection;
            selection.cursor = QTextCursor(editor->document());
            const int end = std::max(0, editor->document()->characterCount() - 1);
            selection.cursor.setPosition(std::min(at, end));
            selection.cursor.movePosition(QTextCursor::EndOfWord, QTextCursor::KeepAnchor);
            if (!selection.cursor.hasSelection() && !selection.cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor))
                selection.cursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor);
            selection.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
            selection.format.setUnderlineColor(QColor::fromRgba(titania::colors::error));
            marks.append(selection);
        }
        editor->setExtraSelections(marks);
    };
    const auto refreshProblem = [=, &model] {
        const auto text = model.problem();
        strip->setVisible(!text.isEmpty());
        problem->setText(text);
        goToProblem->setEnabled(!text.isEmpty());
        mark();
    };
    const auto refreshEditor = [=, &model] { editor->setReadOnly(!model.editable()); };
    QObject::connect(&model, &PgnSourceViewModel::gameChanged, editor, refreshProblem);
    QObject::connect(&model, &PgnSourceViewModel::changed, editor, refreshEditor);
    QObject::connect(&model, &PgnSourceViewModel::gameReplaced, editor, [editor] { editor->setExtraSelections({}); });
    QObject::connect(&model, &PgnSourceViewModel::selectionRequested, editor, [editor](int begin, int end) {
        const int size = std::max(0, editor->document()->characterCount() - 1);
        QTextCursor cursor(editor->document());
        cursor.setPosition(std::min(begin, size));
        cursor.setPosition(std::min(end, size), QTextCursor::KeepAnchor);
        editor->setTextCursor(cursor);
        editor->ensureCursorVisible();
    });
    // The text that a selection begins with decides the position, as for a move that the board selects.
    QObject::connect(editor, &QPlainTextEdit::cursorPositionChanged, &model, [editor, &model] { model.setCaret(editor->textCursor().selectionStart()); });
    QObject::connect(goToProblem, &QAction::triggered, editor, [editor, &model] {
        model.showProblem();
        editor->setFocus();
    });
    QObject::connect(undo, &QAction::triggered, editor, &QPlainTextEdit::undo);
    QObject::connect(redo, &QAction::triggered, editor, &QPlainTextEdit::redo);
    const auto refreshHistory = [=, &model] {
        undo->setEnabled(model.editable() && document->isUndoAvailable());
        redo->setEnabled(model.editable() && document->isRedoAvailable());
    };
    QObject::connect(document, &QTextDocument::undoAvailable, undo, refreshHistory);
    QObject::connect(document, &QTextDocument::redoAvailable, redo, refreshHistory);
    QObject::connect(&model, &PgnSourceViewModel::changed, undo, refreshHistory);
    refreshProblem();
    refreshEditor();
    refreshHistory();
    return widget;
}

QWidget* makeBoard(PgnSourceViewModel& model, const QList<QAction*>& navigation, const QList<QAction*>& annotation)
{
    QVBoxLayout* layout = nullptr;
    auto* widget = pane(layout);
    auto* board = new ocdb::ui::ChessboardWidget({[&model] { return model.position(); },
        [&model](int from, int to, char promotion) { return model.playMove(from, to, promotion); }}, widget);
    board->setObjectName(QStringLiteral("sourceBoard"));
    layout->addWidget(board, 1);
    auto* position = textLabel(widget);
    auto* state = textLabel(widget);
    auto* comment = textLabel(widget);
    layout->addWidget(position);
    layout->addWidget(state);
    layout->addWidget(comment);
    for (const auto& actions : {navigation, annotation}) {
        auto* row = new QHBoxLayout;
        for (auto* action : actions) {
            auto* button = commandButton(widget, action);
            if (action->menu()) button->setPopupMode(QToolButton::InstantPopup);
            row->addWidget(button);
        }
        row->addStretch();
        layout->addLayout(row);
    }
    const auto refresh = [=, &model] {
        board->refresh();
        board->setEnabled(model.editable());
        position->setText(model.position() ? model.positionText() : QObject::tr("No position"));
        state->setText(model.outOfDate());
        state->setVisible(!state->text().isEmpty());
        const auto text = model.comment();
        comment->setText(text.size() > 300 ? text.left(300).simplified() + QChar(0x2026) : text.simplified());
        comment->setVisible(!text.isEmpty());
    };
    QObject::connect(&model, &PgnSourceViewModel::positionChanged, board, refresh);
    QObject::connect(&model, &PgnSourceViewModel::gameChanged, board, refresh);
    QObject::connect(&model, &PgnSourceViewModel::changed, board, [board, &model] { board->setEnabled(model.editable()); });
    refresh();
    return widget;
}

void addTag(QWidget* parent, PgnSourceViewModel& model)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Add Tag"));
    auto* layout = new QFormLayout(&dialog);
    auto* name = new QComboBox(&dialog);
    name->setEditable(true);
    for (const char* tag : {"WhiteElo", "BlackElo", "WhiteTitle", "BlackTitle", "ECO", "Opening", "Variation", "Annotator", "PlyCount",
             "TimeControl", "Termination", "EventDate", "Source", "SetUp", "FEN"}) name->addItem(QString::fromLatin1(tag));
    name->setCurrentText({});
    auto* value = new QLineEdit(&dialog);
    auto* error = textLabel(&dialog);
    error->hide();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QObject::tr("Add Tag"));
    layout->addRow(QObject::tr("Tag"), name);
    layout->addRow(QObject::tr("Value"), value);
    layout->addRow(error);
    layout->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto problem = model.setTag(name->currentText().trimmed(), value->text());
        if (problem.isEmpty()) {
            dialog.accept();
            return;
        }
        error->setText(problem);
        error->show();
    });
    dialog.resize(400, dialog.sizeHint().height());
    dialog.exec();
}

QWidget* makeTags(PgnSourceViewModel& model, QAction* add, QAction* remove)
{
    QVBoxLayout* layout = nullptr;
    auto* widget = pane(layout);
    auto* tags = table(widget, model.tags(), "sourceTags", QObject::tr("Tags"));
    tags->setSelectionBehavior(QAbstractItemView::SelectItems);
    tags->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed);
    tags->horizontalHeader()->resizeSection(0, tags->fontMetrics().horizontalAdvance(QStringLiteral("WhiteTeamCountry")));
    tags->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(tags, 1);
    auto* row = new QHBoxLayout;
    row->addWidget(commandButton(widget, add));
    row->addWidget(commandButton(widget, remove));
    row->addStretch();
    layout->addLayout(row);
    const auto refresh = [=, &model] {
        add->setEnabled(model.editable());
        remove->setEnabled(model.canRemoveTag(tags->currentIndex().row()));
    };
    QObject::connect(tags->selectionModel(), &QItemSelectionModel::currentChanged, remove, refresh);
    QObject::connect(&model, &PgnSourceViewModel::gameChanged, remove, refresh);
    QObject::connect(&model, &PgnSourceViewModel::changed, remove, refresh);
    QObject::connect(add, &QAction::triggered, widget, [widget, &model] { addTag(widget->window(), model); });
    QObject::connect(remove, &QAction::triggered, widget, [tags, &model] { model.removeTag(tags->currentIndex().row()); });
    refresh();
    return widget;
}

QWidget* makeValues(PgnSourceViewModel& model, QAction* undoChange)
{
    QVBoxLayout* layout = nullptr;
    auto* widget = pane(layout);
    auto* top = new QHBoxLayout;
    auto* kind = new QComboBox(widget);
    kind->setObjectName(QStringLiteral("sourceValueKind"));
    kind->setAccessibleName(QObject::tr("Tag"));
    kind->addItems({QObject::tr("Player"), QObject::tr("Event"), QObject::tr("Site"), QObject::tr("Date"), QObject::tr("Round"), QObject::tr("ECO")});
    auto* filter = new QLineEdit(widget);
    filter->setAccessibleName(QObject::tr("Find values"));
    filter->setPlaceholderText(QObject::tr("Find values"));
    filter->setClearButtonEnabled(true);
    top->addWidget(kind);
    top->addWidget(filter, 1);
    layout->addLayout(top);
    auto* values = table(widget, model.values(), "sourceValues", QObject::tr("Tag values"));
    values->horizontalHeader()->setStretchLastSection(false);
    values->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    values->horizontalHeader()->resizeSection(1, values->fontMetrics().horizontalAdvance(QStringLiteral("0,000,000")) + 16);
    layout->addWidget(values, 1);
    auto* replacement = new QLineEdit(widget);
    replacement->setObjectName(QStringLiteral("sourceNewValue"));
    replacement->setAccessibleName(QObject::tr("New value"));
    replacement->setPlaceholderText(QObject::tr("New value"));
    layout->addWidget(replacement);
    auto* row = new QHBoxLayout;
    auto* change = new QToolButton(widget);
    change->setObjectName(QStringLiteral("changeSourceValue"));
    auto* show = new QToolButton(widget);
    show->setText(QObject::tr("Show Games"));
    row->addWidget(change);
    row->addWidget(show);
    row->addWidget(commandButton(widget, undoChange));
    row->addStretch();
    layout->addLayout(row);

    const auto selected = [values] { return values->currentIndex().isValid() ? values->currentIndex().siblingAtColumn(0).data(Qt::UserRole) : QVariant{}; };
    const auto refresh = [=, &model] {
        const auto value = selected();
        const auto games = value.isValid() ? values->currentIndex().siblingAtColumn(1).data(Qt::UserRole).toUInt() : 0;
        change->setText(games == 0 ? QObject::tr("Change Games") : games == 1 ? QObject::tr("Change 1 Game")
            : QObject::tr("Change %1 Games").arg(QLocale().toString(games)));
        change->setEnabled(value.isValid() && !model.busy() && !replacement->text().trimmed().isEmpty() && replacement->text() != value.toString());
        show->setEnabled(value.isValid() && !model.busy());
        replacement->setEnabled(value.isValid());
        undoChange->setEnabled(model.canUndoChange());
    };
    const auto apply = [=, &model] {
        if (change->isEnabled()) model.changeValue(selected().toString(), replacement->text());
    };
    auto* typing = new QTimer(filter);
    typing->setSingleShot(true);
    typing->setInterval(200);
    const auto request = [=, &model] { model.setValues(static_cast<PgnSourceViewModel::Values>(kind->currentIndex()), filter->text()); };
    QObject::connect(filter, &QLineEdit::textChanged, typing, qOverload<>(&QTimer::start));
    QObject::connect(typing, &QTimer::timeout, &model, request);
    QObject::connect(kind, &QComboBox::currentIndexChanged, &model, request);
    QObject::connect(values->selectionModel(), &QItemSelectionModel::currentRowChanged, replacement, [=] {
        replacement->setText(selected().toString());
        refresh();
    });
    // Keep the place in the list when its values load again.
    const auto place = std::make_shared<std::pair<QString, int>>();
    QObject::connect(model.values(), &QAbstractItemModel::modelAboutToBeReset, values, [=] { *place = {selected().toString(), values->currentIndex().row()}; });
    QObject::connect(model.values(), &QAbstractItemModel::modelReset, values, [=] {
        auto* list = values->model();
        if (place->second >= 0 && list->rowCount() > 0) {
            int at = std::min(place->second, list->rowCount() - 1);
            for (int i = std::max(0, at - 500); i < std::min(list->rowCount(), at + 500); ++i)
                if (list->index(i, 0).data(Qt::UserRole).toString() == place->first) at = i;
            values->setCurrentIndex(list->index(at, 0));
        } else {
            replacement->clear();
        }
        refresh();
    });
    QObject::connect(replacement, &QLineEdit::textChanged, change, refresh);
    QObject::connect(replacement, &QLineEdit::returnPressed, change, apply);
    QObject::connect(change, &QToolButton::clicked, change, apply);
    QObject::connect(show, &QToolButton::clicked, &model, [=, &model] { model.showValue(model.valuesKind(), selected().toString()); });
    QObject::connect(&model, &PgnSourceViewModel::changed, change, refresh);
    QObject::connect(undoChange, &QAction::triggered, &model, &PgnSourceViewModel::undoChange);
    refresh();
    return widget;
}

QWidget* makeProblems(PgnSourceViewModel& model, QAction* check)
{
    QVBoxLayout* layout = nullptr;
    auto* widget = pane(layout);
    auto* row = new QHBoxLayout;
    auto* text = textLabel(widget);
    row->addWidget(text, 1);
    row->addWidget(commandButton(widget, check));
    layout->addLayout(row);
    auto* problems = table(widget, model.problems(), "sourceProblems", QObject::tr("Problems"));
    auto* header = problems->horizontalHeader();
    const int character = header->fontMetrics().horizontalAdvance(u'0');
    header->resizeSection(0, 10 * character);
    header->resizeSection(1, 40 * character);
    header->resizeSection(2, 20 * character);
    header->setStretchLastSection(true);
    layout->addWidget(problems, 1);
    const auto refresh = [=, &model] { text->setText(model.checkText()); };
    QObject::connect(model.problems(), &QAbstractItemModel::modelReset, text, refresh);
    QObject::connect(model.problems(), &QAbstractItemModel::rowsRemoved, text, refresh);
    QObject::connect(problems, &QTableView::clicked, &model, [&model](const QModelIndex& index) { model.openProblem(index.row()); });
    QObject::connect(problems, &QTableView::activated, &model, [&model](const QModelIndex& index) { model.openProblem(index.row()); });
    refresh();
    return widget;
}

}

bool ocdb::ui::confirmDiscardSourceEdits(PgnSourceViewModel& model, QMainWindow& window)
{
    if (model.job() == Job::saving || model.job() == Job::changing) {
        window.statusBar()->showMessage(QObject::tr("Wait until the file is saved, or cancel saving."), 6000);
        return false;
    }
    if (model.restoring()) {
        window.statusBar()->showMessage(QObject::tr("Wait until the changes are restored."), 6000);
        return false;
    }
    model.commit();
    const auto games = model.modifiedGames();
    if (games == 0) return true;
    const auto name = QFileInfo(model.path()).fileName();
    QMessageBox decision(QMessageBox::Question, QObject::tr("Discard unsaved changes?"),
        games == 1 ? QObject::tr("One game in %1 has changes that are not saved.").arg(name)
            : QObject::tr("%1 games in %2 have changes that are not saved.").arg(QLocale().toString(games), name), QMessageBox::NoButton, &window);
    decision.setTextFormat(Qt::PlainText);
    auto* discard = decision.addButton(QObject::tr("Discard Changes"), QMessageBox::DestructiveRole);
    auto* cancel = decision.addButton(QMessageBox::Cancel);
    decision.setDefaultButton(cancel);
    decision.setEscapeButton(cancel);
    decision.exec();
    return decision.clickedButton() == discard;
}

ocdb::ui::PgnSourcePanes ocdb::ui::makePgnSourcePanes(
    PgnSourceViewModel& model, WorkspaceViewModel& workspace, QMainWindow& window, const PgnSourceMenus& menus)
{
    const auto action = [&window](QMenu& menu, const QString& text, const char* id, const QKeySequence& shortcut = {}) {
        auto* item = new QAction(text, &window);
        item->setObjectName(QString::fromLatin1(id));
        item->setIconText(text); // Buttons keep the ellipsis.
        if (!shortcut.isEmpty()) item->setShortcut(shortcut);
        menu.addAction(item);
        return item;
    };
    const auto openFile = [&model, &window](const QString& path) {
        if (!path.isEmpty() && confirmDiscardSourceEdits(model, window)) model.open(path);
    };

    // File
    auto* settings = menus.file.actions().front();
    const auto fileAction = [&](const QString& text, const char* id, const QKeySequence& shortcut = {}) {
        auto* item = action(menus.file, text, id, shortcut);
        menus.file.insertAction(settings, item);
        return item;
    };
    auto* open = fileAction(QObject::tr("&Open PGN File…"), "openPgnSource", QKeySequence::Open);
    auto* recent = new QMenu(QObject::tr("Open &Recent"), &menus.file);
    menus.file.insertMenu(settings, recent);
    menus.file.insertSeparator(settings);
    auto* save = fileAction(QObject::tr("&Save"), "savePgnSource", QKeySequence::Save);
    auto* saveAs = fileAction(QObject::tr("Save &As…"), "savePgnSourceAs", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    QObject::connect(open, &QAction::triggered, &window, [&model, &window, openFile] {
        const auto recentFiles = QSettings().value(QStringLiteral("pgnSource/recent")).toStringList();
        const auto start = model.isOpen() ? model.path() : recentFiles.value(0);
        openFile(QFileDialog::getOpenFileName(&window, QObject::tr("Open PGN File"), start.isEmpty() ? QString{} : QFileInfo(start).absolutePath(),
            QObject::tr("PGN files (*.pgn);;All files (*)")));
    });
    const auto fillRecent = [recent, openFile] {
        recent->clear();
        for (const auto& path : QSettings().value(QStringLiteral("pgnSource/recent")).toStringList()) {
            auto* item = recent->addAction(QDir::toNativeSeparators(path).replace(u'&', QStringLiteral("&&")));
            QObject::connect(item, &QAction::triggered, recent, [openFile, path] { openFile(path); });
        }
        recent->menuAction()->setEnabled(!recent->isEmpty());
    };
    fillRecent();
    QObject::connect(save, &QAction::triggered, &model, [&model] { model.save(); });
    QObject::connect(saveAs, &QAction::triggered, &window, [&model, &window] {
        QFileDialog output(&window, QObject::tr("Save PGN File As"), QFileInfo(model.path()).absolutePath(), QObject::tr("PGN files (*.pgn)"));
        output.setAcceptMode(QFileDialog::AcceptSave);
        output.setDefaultSuffix(QStringLiteral("pgn"));
        output.selectFile(QFileInfo(model.path()).fileName());
        if (output.exec() == QDialog::Accepted) model.save(output.selectedFiles().value(0));
    });

    // Edit
    auto* undo = action(menus.edit, QObject::tr("Undo"), "undoSource", QKeySequence::Undo);
    auto* redo = action(menus.edit, QObject::tr("Redo"), "redoSource");
    redo->setShortcuts(QKeySequence::Redo);
    auto* revert = action(menus.edit, QObject::tr("Revert Game"), "revertSourceGame");
    auto* undoChange = action(menus.edit, QObject::tr("Undo Tag Change"), "undoTagChange");
    menus.edit.addSeparator();
    auto* find = action(menus.edit, QObject::tr("Find Games"), "findSourceGames", QKeySequence::Find);
    QObject::connect(revert, &QAction::triggered, &model, &PgnSourceViewModel::revertGame);

    // Game. Plain arrow keys move the caret in the source.
    auto* first = action(menus.game, QObject::tr("First"), "sourceFirst", QKeySequence(Qt::ALT | Qt::Key_Home));
    auto* back = action(menus.game, QObject::tr("Back"), "sourceBack", QKeySequence(Qt::ALT | Qt::Key_Left));
    auto* next = action(menus.game, QObject::tr("Next"), "sourceNext", QKeySequence(Qt::ALT | Qt::Key_Right));
    auto* last = action(menus.game, QObject::tr("Last"), "sourceLast", QKeySequence(Qt::ALT | Qt::Key_End));
    auto* goToProblem = action(menus.game, QObject::tr("Go to Problem"), "goToSourceProblem", QKeySequence(Qt::Key_F8));
    menus.game.addSeparator();
    auto* previousGame = action(menus.game, QObject::tr("Previous Game"), "previousSourceGame", QKeySequence(Qt::ALT | Qt::Key_Up));
    auto* nextGame = action(menus.game, QObject::tr("Next Game"), "nextSourceGame", QKeySequence(Qt::ALT | Qt::Key_Down));
    menus.game.addSeparator();
    auto* deleteLine = action(menus.game, QObject::tr("Delete Line from Here"), "deleteSourceLine");
    auto* deleteGame = action(menus.game, QObject::tr("Delete Game"), "deleteSourceGame");
    QObject::connect(first, &QAction::triggered, &model, &PgnSourceViewModel::first);
    QObject::connect(back, &QAction::triggered, &model, &PgnSourceViewModel::previous);
    QObject::connect(next, &QAction::triggered, &model, &PgnSourceViewModel::next);
    QObject::connect(last, &QAction::triggered, &model, &PgnSourceViewModel::last);
    QObject::connect(deleteLine, &QAction::triggered, &model, &PgnSourceViewModel::deleteLine);
    QObject::connect(deleteGame, &QAction::triggered, &model, &PgnSourceViewModel::deleteGame);

    // Annotations
    auto* comment = action(menus.annotations, QObject::tr("Comment…"), "sourceComment", QKeySequence(Qt::CTRL | Qt::Key_K));
    auto* symbols = new QMenu(QObject::tr("Move Symbol"), &menus.annotations);
    symbols->menuAction()->setObjectName(QStringLiteral("sourceSymbols"));
    menus.annotations.addMenu(symbols);
    auto* symbolGroup = new QActionGroup(symbols);
    for (const int nag : {0, 1, 2, 3, 4, 5, 6}) {
        const std::array names{QObject::tr("None"), QObject::tr("Good move"), QObject::tr("Mistake"), QObject::tr("Brilliant move"),
            QObject::tr("Blunder"), QObject::tr("Interesting move"), QObject::tr("Dubious move")};
        const auto& name = names[static_cast<std::size_t>(nag)];
        auto* item = symbols->addAction(nag == 0 ? name : QStringLiteral("%1  %2").arg(GamePreviewViewModel::nagLabel(nag), name));
        item->setCheckable(true);
        item->setData(nag);
        symbolGroup->addAction(item);
        QObject::connect(item, &QAction::triggered, &model, [&model, nag] { model.setSymbol(nag); });
    }
    menus.annotations.addSeparator();
    auto* addTagAction = action(menus.annotations, QObject::tr("Add Tag…"), "addSourceTag");
    auto* removeTagAction = action(menus.annotations, QObject::tr("Remove Tag"), "removeSourceTag");
    QObject::connect(comment, &QAction::triggered, &window, [&model, &window] {
        editCommentText(&window, QObject::tr("Comment"), model.comment(), [&model](const QString& text) { return model.setComment(text); });
    });

    // Tools
    auto* check = action(menus.tools, QObject::tr("Check File"), "checkPgnSource");
    menus.tools.addSeparator();
    auto* import = action(menus.tools, QObject::tr("Import into Clipbase"), "importPgnSource");
    auto* extract = action(menus.tools, QObject::tr("Open in PGN Tools"), "extractPgnSource");
    const auto saved = QObject::tr("These tools read the saved file");
    import->setStatusTip(saved);
    extract->setStatusTip(saved);
    QObject::connect(check, &QAction::triggered, &model, &PgnSourceViewModel::check);
    QObject::connect(import, &QAction::triggered, &workspace, [&model, &workspace] {
        workspace.importToClipbase(model.path(), WorkspaceViewModel::PgnTextEncoding::mixed_utf8_windows1252);
    });
    QObject::connect(extract, &QAction::triggered, &workspace, [&model, &workspace] { workspace.openInPgnTools({model.path()}); });

    const PgnSourcePanes panes{makeGames(model, previousGame, nextGame, find), makeSource(model, undo, redo, goToProblem),
        makeBoard(model, {first, back, next, last}, {comment, symbols->menuAction(), deleteLine}), makeTags(model, addTagAction, removeTagAction),
        makeValues(model, undoChange), makeProblems(model, check)};

    auto& status = *window.statusBar();
    auto* edited = new QLabel(&status);
    auto* encoding = new QLabel(&status);
    encoding->setContentsMargins(0, 0, 8, 0);
    auto* job = new QLabel(&status);
    auto* progress = new QProgressBar(&status);
    progress->setFixedWidth(160);
    progress->setTextVisible(false);
    auto* cancel = new QToolButton(&status);
    cancel->setObjectName(QStringLiteral("cancelSourceJob"));
    cancel->setText(QObject::tr("Cancel"));
    for (QWidget* item : {static_cast<QWidget*>(job), static_cast<QWidget*>(progress), static_cast<QWidget*>(cancel), static_cast<QWidget*>(edited), static_cast<QWidget*>(encoding)})
        status.addPermanentWidget(item);
    QObject::connect(cancel, &QToolButton::clicked, &model, &PgnSourceViewModel::cancel);
    QObject::connect(&model, &PgnSourceViewModel::message, &status, [&status](const QString& text) { status.showMessage(text, 10000); });

    const auto refreshMoves = [=, &model] {
        first->setEnabled(model.canGoBack());
        back->setEnabled(model.canGoBack());
        next->setEnabled(model.canGoForward());
        last->setEnabled(model.canGoForward());
        comment->setEnabled(model.canAnnotate());
        symbols->menuAction()->setEnabled(model.onMove());
        deleteLine->setEnabled(model.onMove());
        for (auto* item : symbolGroup->actions()) item->setChecked(item->data().toInt() == model.symbol());
    };
    const auto refresh = [=, &model, &window, &workspace] {
        const bool busy = model.busy();
        const bool ready = model.isOpen() && !busy;
        open->setEnabled(!busy);
        recent->menuAction()->setEnabled(!busy && !recent->isEmpty());
        const auto changedGames = model.modifiedGames();
        save->setEnabled(ready && (changedGames != 0 || model.currentModified()));
        saveAs->setEnabled(ready);
        check->setEnabled(ready);
        import->setEnabled(ready && !save->isEnabled() && !workspace.importing());
        extract->setEnabled(ready && !save->isEnabled());
        revert->setEnabled(model.editable() && model.currentModified());
        deleteGame->setEnabled(model.editable());
        job->setText(model.jobText());
        job->setVisible(busy);
        progress->setVisible(busy);
        const int permille = model.permille();
        progress->setRange(0, permille < 0 ? 0 : 1000);
        progress->setValue(permille);
        cancel->setVisible(busy && model.job() != Job::changing);
        edited->setText(changedGames == 1 ? QObject::tr("1 game changed") : QObject::tr("%1 games changed").arg(QLocale().toString(changedGames)));
        edited->setVisible(changedGames != 0);
        encoding->setText(model.encoding());
        encoding->setVisible(ready);
        window.setWindowTitle(QObject::tr("%1[*] — Homebase").arg(model.isOpen() ? QFileInfo(model.path()).fileName() : QObject::tr("PGN Source")));
        window.setWindowModified(save->isEnabled());
        refreshMoves();
    };
    QObject::connect(&model, &PgnSourceViewModel::changed, &window, refresh);
    QObject::connect(&model, &PgnSourceViewModel::positionChanged, &window, refreshMoves);
    QObject::connect(&workspace, &WorkspaceViewModel::importingChanged, &window, refresh);
    QObject::connect(&workspace, &WorkspaceViewModel::importFinished, &status, [&status](bool, const QString& text) { status.showMessage(text, 10000); });
    QObject::connect(&workspace, &WorkspaceViewModel::pgnSourceRequested, &window, openFile);
    QObject::connect(&model, &PgnSourceViewModel::changed, recent, [&model, fillRecent, remembered = QString{}]() mutable {
        if (model.path().isEmpty() || model.path() == remembered || model.job() == Job::opening) return;
        remembered = model.path();
        rememberFile(remembered);
        fillRecent();
    });
    refresh();
    return panes;
}
