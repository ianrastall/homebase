#include "board_notation.hpp"

#include "game_preview_pane.hpp"

#include <ocdb/game_preview_view_model.hpp>

#include <QAbstractTableModel>
#include <QActionGroup>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QSettings>
#include <QStackedWidget>
#include <QTableView>
#include <QTextBrowser>
#include <QTextCursor>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

using Model = ocdb::GamePreviewViewModel;

// The whole game with its variations. Only one section is laid out at a time.
class GameNotation final : public QTextBrowser {
public:
    GameNotation(Model& model, QWidget* parent) : QTextBrowser(parent), model_(model)
    {
        document()->setDefaultFont(ocdb::ui::notationFont(font()));
        document()->setDocumentMargin(8);
        setOpenLinks(false);
        setObjectName(QStringLiteral("gameNotation"));
        setAccessibleName(tr("Game notation with variations"));
        connect(this, &QTextBrowser::anchorClicked, this, [this](const QUrl& link) {
            bool parsed = false;
            const auto node = link.fragment().toULongLong(&parsed);
            if (parsed) model_.openVariation(node);
            else show(link.fragment() == u"earlier" ? first_ - section : first_ + section);
        });
        connect(&model, &Model::gameChanged, this, &GameNotation::refresh);
        connect(&model, &Model::positionChanged, this, &GameNotation::refresh);
        connect(&model, &Model::editorChanged, this, &GameNotation::refresh);
    }

protected:
    void showEvent(QShowEvent* event) override
    {
        QTextBrowser::showEvent(event);
        refresh();
    }

private:
    static constexpr int section = 256;

    void refresh()
    {
        if (!isVisible()) return;
        const int index = model_.notationIndex();
        const bool changed = tree_ != model_.explorerRevision() || edits_ != model_.editRevision();
        // An edit that leaves the position alone, such as saving, also arrives here.
        if (!changed && index == index_) return;
        index_ = index;
        if (changed || index < first_ || index - first_ >= ranges_.size()) show(std::max(0, index) / section * section);
        else select();
    }

    void show(int first)
    {
        first_ = first;
        tree_ = model_.explorerRevision();
        edits_ = model_.editRevision();
        const auto moves = model_.notationMoves(first, section);
        ranges_.clear();
        ranges_.reserve(moves.size());
        setExtraSelections({});
        document()->setLayoutEnabled(false);
        document()->clear();
        QTextCursor cursor(document());
        const auto link = [&cursor](const QString& text, const QString& target, int weight = QFont::Normal) {
            QTextCharFormat format;
            format.setAnchor(true);
            format.setAnchorHref(u'#' + target);
            format.setFontWeight(weight);
            cursor.insertText(text, format);
        };
        const auto annotation = [&cursor](const QString& text) {
            if (text.isEmpty()) return;
            QTextCharFormat format;
            format.setFontItalic(true);
            cursor.insertText(text + QStringLiteral("  "), format);
        };
        if (first > 0) link(tr("Earlier moves"), QStringLiteral("earlier"));
        for (qsizetype i = 0; i < moves.size(); ++i) {
            const auto& move = moves[i];
            if (i == 0 || move.startsLine) {
                QTextBlockFormat block;
                block.setIndent(std::min(move.depth, 6));
                if (i == 0 && first == 0) cursor.setBlockFormat(block);
                else cursor.insertBlock(block);
            }
            annotation(move.before);
            const int start = cursor.position();
            auto text = move.text;
            if (move.node != 0) text.replace(u' ', QChar::Nbsp);
            link(text, QString::number(move.node), move.depth == 0 && move.node != 0 ? QFont::DemiBold : QFont::Normal);
            ranges_.append({start, cursor.position()});
            cursor.insertText(QStringLiteral("  "), QTextCharFormat{});
            annotation(move.after);
        }
        if (first + section < model_.notationSize()) {
            cursor.insertBlock(QTextBlockFormat{});
            link(tr("Later moves"), QStringLiteral("later"));
        }
        document()->setLayoutEnabled(true);
        moveCursor(QTextCursor::Start);
        select();
    }

    void select()
    {
        if (index_ < first_ || index_ - first_ >= ranges_.size()) return;
        const auto [start, end] = ranges_[index_ - first_];
        QTextCursor cursor(document());
        cursor.setPosition(start);
        setTextCursor(cursor);
        ensureCursorVisible();
        cursor.setPosition(end, QTextCursor::KeepAnchor);
        ExtraSelection selected;
        selected.cursor = cursor;
        selected.format.setBackground(palette().brush(QPalette::Highlight));
        selected.format.setForeground(palette().brush(QPalette::HighlightedText));
        setExtraSelections({selected});
    }

    Model& model_;
    QList<QPair<int, int>> ranges_;
    int first_ = 0;
    int index_ = -1;
    quint64 tree_ = 0;
    quint64 edits_ = 0;
};

// The selected line in two columns. Cells read the model on demand.
class ScoreSheetModel final : public QAbstractTableModel {
public:
    ScoreSheetModel(Model& model, QObject* parent) : QAbstractTableModel(parent), model_(model)
    {
        connect(&model, &Model::gameChanged, this, [this] {
            beginResetModel();
            blackFirst_ = model_.moves().size() > 1 && model_.moves()[1].contains(QStringLiteral("... "));
            endResetModel();
        });
    }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        const auto moves = std::max<qsizetype>(0, model_.moves().size() - 1);
        return parent.isValid() || moves == 0 ? 0 : static_cast<int>((moves + blackFirst_ + 1) / 2);
    }

    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : 3; }

    // Zero for a cell without a move.
    int ply(const QModelIndex& cell) const
    {
        if (!cell.isValid() || cell.column() == 0) return 0;
        const int ply = cell.row() * 2 + cell.column() - blackFirst_;
        return ply < model_.moves().size() ? std::max(0, ply) : 0;
    }

    QModelIndex indexFor(int ply) const
    {
        const int half = ply - 1 + blackFirst_;
        return ply > 0 ? index(half / 2, half % 2 + 1) : QModelIndex{};
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return QAbstractTableModel::headerData(section, orientation, role);
        return section == 0 ? tr("Move") : section == 1 ? tr("White") : tr("Black");
    }

    Qt::ItemFlags flags(const QModelIndex& cell) const override 
    {
        return ply(cell) ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::ItemIsEnabled;
    }

    QVariant data(const QModelIndex& cell, int role) const override
    {
        if (!cell.isValid()) return {};
        if (role == Qt::TextAlignmentRole)
            return static_cast<int>((cell.column() == 0 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
        if (cell.column() == 0) {
            if (role != Qt::DisplayRole) return {};
            const auto& label = model_.moves()[cell.row() == 0 ? 1 : cell.row() * 2 + 1 - blackFirst_];
            return label.left(label.indexOf(u'.'));
        }
        const int move = ply(cell);
        if (!move) return {};
        if (role == Qt::DisplayRole) {
            const auto& label = model_.moves()[move];
            return QString(label.mid(label.indexOf(u' ') + 1) + model_.notationSymbols(move));
        }
        if (role == Qt::ToolTipRole)
            return QString(model_.notationAnnotations(move, true) + u' ' + model_.notationAnnotations(move, false)).trimmed();
        return {};
    }

private:
    Model& model_;
    int blackFirst_ = 0;
};

QTableView* makeScoreSheet(Model& model, QWidget* parent)
{
    auto* sheet = new QTableView(parent);
    sheet->setObjectName(QStringLiteral("scoreSheet"));
    sheet->setAccessibleName(QObject::tr("Score sheet"));
    sheet->setFont(ocdb::ui::notationFont(sheet->font()));
    auto* rows = new ScoreSheetModel(model, sheet);
    sheet->setModel(rows);
    sheet->setAlternatingRowColors(true);
    sheet->setEditTriggers(QAbstractItemView::NoEditTriggers);
    sheet->setSelectionMode(QAbstractItemView::SingleSelection);
    sheet->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    sheet->verticalHeader()->setDefaultSectionSize(sheet->fontMetrics().height() + 8);
    sheet->verticalHeader()->hide();
    auto* headings = sheet->horizontalHeader();
    headings->setSectionResizeMode(QHeaderView::Stretch);
    headings->setSectionResizeMode(0, QHeaderView::Fixed);
    headings->resizeSection(0, headings->fontMetrics().horizontalAdvance(QObject::tr("Move")) + 32);
    const auto follow = [sheet, rows, &model] {
        const auto cell = rows->indexFor(model.position() ? model.ply() : 0);
        if (cell == sheet->currentIndex()) return;
        sheet->setCurrentIndex(cell);
        if (cell.isValid()) sheet->scrollTo(cell);
    };
    QObject::connect(&model, &Model::gameChanged, sheet, follow);
    QObject::connect(&model, &Model::positionChanged, sheet, follow);
    QObject::connect(sheet->selectionModel(), &QItemSelectionModel::currentChanged, sheet, [rows, &model](const QModelIndex& cell) {
        if (const int ply = rows->ply(cell)) model.goToPly(ply);
    });
    return sheet;
}

}

void ocdb::ui::addNotationViews(QWidget* notation, GamePreviewViewModel& model, QMenu& commands)
{
    auto* layout = qobject_cast<QVBoxLayout*>(notation->layout());
    auto* line = notation->findChild<QTextBrowser*>(QStringLiteral("previewMoves"));
    auto* views = new QStackedWidget(notation);
    views->setObjectName(QStringLiteral("notationViews"));
    delete layout->replaceWidget(line, views);
    views->addWidget(line);
    views->addWidget(new GameNotation(model, views));
    views->addWidget(makeScoreSheet(model, views));

    const auto setting = QStringLiteral("board/notationView");
    const int chosen = std::clamp(QSettings().value(setting, 0).toInt(), 0, views->count() - 1);
    auto* choices = new QHBoxLayout;
    auto* choice = new QComboBox(notation);
    choice->setObjectName(QStringLiteral("notationView"));
    auto* label = new QLabel(QObject::tr("View"), notation);
    label->setBuddy(choice);
    choice->setAccessibleName(QObject::tr("Notation view"));
    choices->addWidget(label);
    choices->addWidget(choice);
    auto* group = new QActionGroup(notation);
    const QString titles[]{QObject::tr("Selected Line"), QObject::tr("Full Game"), QObject::tr("Score Sheet")};
    for (int i = 0; i < views->count(); ++i) {
        auto* action = commands.addAction(titles[i]);
        action->setCheckable(true);
        action->setChecked(i == chosen);
        group->addAction(action);
        choice->addItem(titles[i]);
        QObject::connect(action, &QAction::triggered, views, [views, choice, setting, i] {
            views->setCurrentIndex(i);
            choice->setCurrentIndex(i);
            QSettings().setValue(setting, i);
        });
    }
    choices->addStretch();
    layout->insertLayout(0, choices);
    QObject::connect(choice, &QComboBox::activated, views, [group](int index) { group->actions().at(index)->trigger(); });
    views->setCurrentIndex(chosen);
    choice->setCurrentIndex(chosen);
}
