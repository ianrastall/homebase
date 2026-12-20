#include "game_preview_pane.hpp"
#include "chessboard_widget.hpp"

#include <ocdb/game_preview_view_model.hpp>

#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QTextBrowser>
#include <QTextCursor>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

QLabel* caption(QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

class InlineNotation final : public QTextBrowser {
public:
    explicit InlineNotation(QWidget* parent) : QTextBrowser(parent)
    {
        document()->setDefaultFont(ocdb::ui::notationFont(font()));
        document()->setDocumentMargin(8);
        setOpenLinks(false);
        setObjectName(QStringLiteral("previewMoves"));
        setAccessibleName(tr("Game notation"));
    }

    void setMoves(const ocdb::GamePreviewViewModel& model)
    {
        const auto& moves = model.moves();
        constexpr int section = 256;
        firstPly_ = model.editorReady() ? model.ply() / section * section : 0;
        const auto end = model.editorReady() ? std::min(moves.size(), qsizetype(firstPly_ + section)) : moves.size();
        ranges_.clear();
        ranges_.reserve(end - firstPly_);
        document()->setLayoutEnabled(false);
        document()->clear();
        QTextCursor cursor(document());
        const auto insertAnnotation = [&cursor](const QString& annotation) {
            if (annotation.isEmpty()) return;
            QTextCharFormat format;
            format.setFontItalic(true);
            cursor.insertText(QStringLiteral(" %1 ").arg(annotation), format);
        };
        for (int ply = firstPly_; ply < end; ++ply) {
            auto label = moves[ply];
            if (ply == 1) cursor.insertBlock();
            if (ply > firstPly_ && ply > 1) cursor.insertText(QStringLiteral("  "), QTextCharFormat{});
            if (ply > firstPly_ && ply > 1 && label.contains(QStringLiteral("... "))) label = label.mid(label.indexOf(u' ') + 1);
            if (ply > 0) label.replace(u' ', QChar::Nbsp);
            insertAnnotation(model.notationAnnotations(ply, true));
            QTextCharFormat format;
            format.setAnchor(true);
            format.setAnchorHref(QStringLiteral("#%1").arg(ply));
            const int start = cursor.position();
            cursor.insertText(label, format);
            ranges_.append({start, cursor.position()});
            insertAnnotation(model.notationAnnotations(ply, false));
            const int continuations = model.continuationCount(ply);
            if (continuations > 1) cursor.insertText(tr(" (%n lines)", nullptr, continuations), format);
        }
        document()->setLayoutEnabled(true);
    }

    void showPly(const ocdb::GamePreviewViewModel& model, int ply)
    {
        if (ply < 0) {
            setExtraSelections({});
            return;
        }
        if (ply < firstPly_ || ply - firstPly_ >= ranges_.size()) setMoves(model);
        const auto [start, end] = ranges_[ply - firstPly_];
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

private:
    QList<QPair<int, int>> ranges_;
    int firstPly_ = 0;
};

}

QFont ocdb::ui::notationFont(QFont font)
{
    font.setFamilies({QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
        QFontDatabase::systemFont(QFontDatabase::FixedFont).family()});
    font.setPointSizeF(std::max(13.0, font.pointSizeF() * 1.3));
    return font;
}

ocdb::ui::GamePreviewPanes ocdb::ui::makeGamePreviewPanes(GamePreviewViewModel& model, const QString& emptyText, QLabel* boardStatus)
{
    auto* boardPane = new QWidget;
    auto* boardLayout = new QVBoxLayout(boardPane);
    boardLayout->setContentsMargins(12, 12, 12, 4);
    boardLayout->setSpacing(8);
    auto* title = caption(boardPane);
    auto emphasis = title->font();
    emphasis.setWeight(QFont::DemiBold);
    title->setFont(emphasis);
    auto* details = caption(boardPane);
    auto* board = new ChessboardWidget(model, boardPane);
    board->setObjectName(QStringLiteral("previewChessBoard"));
    auto* side = boardStatus ? boardStatus : caption(boardPane);
    boardLayout->addWidget(title);
    boardLayout->addWidget(details);
    boardLayout->addWidget(board, 1);
    if (!boardStatus) boardLayout->addWidget(side);

    auto* notation = new QWidget;
    auto* moveLayout = new QVBoxLayout(notation);
    moveLayout->setContentsMargins(12, 4, 12, 12);
    moveLayout->setSpacing(8);
    auto* moves = new InlineNotation(notation);
    moveLayout->addWidget(moves, 1);
    auto* navigation = new QHBoxLayout;
    const auto button = [notation, navigation](const QString& label) {
        auto* control = new QToolButton(notation);
        control->setText(label);
        control->setToolButtonStyle(Qt::ToolButtonTextOnly);
        navigation->addWidget(control);
        return control;
    };
    auto* first = button(QObject::tr("First"));
    auto* previous = button(QObject::tr("Back"));
    auto* next = button(QObject::tr("Next"));
    auto* last = button(QObject::tr("Last"));
    auto* returnToGame = new QToolButton(notation);
    returnToGame->setText(boardStatus ? QObject::tr("Return to Main Line") : QObject::tr("Return to Game"));
    returnToGame->setToolButtonStyle(Qt::ToolButtonTextOnly);
    auto* branches = new QWidget(notation);
    auto* branchLayout = new QHBoxLayout(branches);
    branchLayout->setContentsMargins(0, 0, 0, 0);
    auto* branchChoice = new QComboBox(branches);
    branchChoice->setObjectName(QStringLiteral("continuations"));
    auto* branchLabel = new QLabel(QObject::tr("Continuations"), branches);
    branchLabel->setBuddy(branchChoice);
    branchChoice->setAccessibleName(branchLabel->text());
    branchLayout->addWidget(branchLabel);
    branchLayout->addWidget(branchChoice, 1);
    branchLayout->addWidget(returnToGame);
    moveLayout->addWidget(branches);
    moveLayout->addLayout(navigation);

    const auto updatePosition = [=, &model] {
        const auto* position = model.position();
        const int ply = model.ply();
        first->setEnabled(position && ply > 0);
        previous->setEnabled(first->isEnabled());
        next->setEnabled(position && ply + 1 < model.moves().size());
        last->setEnabled(next->isEnabled());
        auto choices = model.continuations();
        if (choices.size() > 1) {
            choices.front() = QObject::tr("%1 (main)").arg(choices.front());
            branchChoice->clear();
            branchChoice->addItems(choices);
            branchChoice->setCurrentIndex(model.currentContinuation());
        }
        branchChoice->setVisible(choices.size() > 1);
        branchLabel->setVisible(choices.size() > 1);
        returnToGame->setVisible(model.analyzing());
        branches->setVisible(choices.size() > 1 || model.analyzing());
        side->setText(position ? position->whiteToMove ? QObject::tr("White to move") : QObject::tr("Black to move") : QString{});
        side->setVisible(position != nullptr);
        moves->showPly(model, position ? ply : -1);
    };
    const auto updateGame = [=, &model] {
        const auto* position = model.position();
        const auto information = model.status().isEmpty() ? emptyText : model.status();
        title->setText(position ? model.title() : information);
        const auto description = model.status().isEmpty() ? model.details()
            : QObject::tr("%1 · %2").arg(model.details(), model.status());
        details->setText(model.analyzing() ? (model.editorReady() ? QObject::tr("%1 · Variation")
            : QObject::tr("%1 · Analysis line")).arg(description) : description);
        details->setVisible(position && !description.isEmpty());
        moves->setMoves(model);
        updatePosition();
    };
    QObject::connect(&model, &GamePreviewViewModel::gameChanged, boardPane, updateGame);
    QObject::connect(&model, &GamePreviewViewModel::positionChanged, boardPane, updatePosition);
    QObject::connect(moves, &QTextBrowser::anchorClicked, notation, [&model](const QUrl& link) {
        bool parsed = false;
        const int ply = link.fragment().toInt(&parsed);
        if (parsed) model.goToPly(ply);
    });
    QObject::connect(first, &QToolButton::clicked, &model, &GamePreviewViewModel::first);
    QObject::connect(previous, &QToolButton::clicked, &model, &GamePreviewViewModel::previous);
    QObject::connect(next, &QToolButton::clicked, &model, &GamePreviewViewModel::next);
    QObject::connect(last, &QToolButton::clicked, &model, &GamePreviewViewModel::last);
    QObject::connect(returnToGame, &QToolButton::clicked, &model, &GamePreviewViewModel::returnToGame);
    QObject::connect(branchChoice, &QComboBox::activated, &model, &GamePreviewViewModel::chooseContinuation);
    updateGame();
    return {boardPane, notation, board};
}
