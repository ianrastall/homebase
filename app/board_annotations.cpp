#include "board_annotations.hpp"

#include <ocdb/game_preview_view_model.hpp>

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

using ocdb::GamePreviewViewModel;

void editComment(QWidget* parent, GamePreviewViewModel& model, int index, const ocdb::BoardAnnotation& item)
{
    ocdb::ui::editCommentText(parent, index < 0 ? QObject::tr("Add Comment") : QObject::tr("Edit Comment"), item.text, [&](const QString& text) {
        return model.setComment(index, text) ? QString{} : item.lineComment ? QObject::tr("Enter the comment on one line.")
            : QObject::tr("A PGN comment cannot contain a closing brace (}).");
    });
}

}

void ocdb::ui::editCommentText(QWidget* parent, const QString& title, const QString& text, const std::function<QString(const QString&)>& apply)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    auto* layout = new QVBoxLayout(&dialog);
    auto* editor = new QPlainTextEdit(text, &dialog);
    editor->setObjectName(QStringLiteral("boardCommentText"));
    auto* label = new QLabel(QObject::tr("Comment"), &dialog);
    label->setBuddy(editor);
    editor->setAccessibleName(label->text());
    auto* error = new QLabel(&dialog);
    error->setWordWrap(true);
    error->hide();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(label);
    layout->addWidget(editor);
    layout->addWidget(error);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto problem = apply(editor->toPlainText());
        if (problem.isEmpty()) {
            dialog.accept();
            return;
        }
        error->setText(problem);
        error->show();
        editor->setFocus();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(480, 240);
    editor->setFocus();
    dialog.exec();
}

namespace {

void editNag(QWidget* parent, GamePreviewViewModel& model, int index, int current)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(index < 0 ? QObject::tr("Add NAG") : QObject::tr("Edit NAG"));
    auto* layout = new QFormLayout(&dialog);
    auto* choice = new QComboBox(&dialog);
    choice->addItem(QObject::tr("Custom"));
    choice->addItem(QObject::tr("!  Good move"), 1);
    choice->addItem(QObject::tr("?  Mistake"), 2);
    choice->addItem(QObject::tr("!!  Brilliant move"), 3);
    choice->addItem(QObject::tr("??  Blunder"), 4);
    choice->addItem(QObject::tr("!?  Interesting move"), 5);
    choice->addItem(QObject::tr("?!  Dubious move"), 6);
    choice->addItem(QObject::tr("=  Equal position"), 10);
    choice->addItem(QObject::tr("⩲  White has a slight advantage"), 14);
    choice->addItem(QObject::tr("⩱  Black has a slight advantage"), 15);
    choice->addItem(QObject::tr("±  White has a moderate advantage"), 16);
    choice->addItem(QObject::tr("∓  Black has a moderate advantage"), 17);
    auto* code = new QSpinBox(&dialog);
    code->setObjectName(QStringLiteral("boardNagCode"));
    code->setRange(0, 65535);
    code->setValue(current);
    choice->setCurrentIndex(qMax(0, choice->findData(current)));
    QObject::connect(choice, &QComboBox::activated, &dialog, [=](int row) {
        if (row > 0) code->setValue(choice->itemData(row).toInt());
        else code->setFocus();
    });
    QObject::connect(code, &QSpinBox::valueChanged, &dialog, [=](int value) {
        choice->setCurrentIndex(qMax(0, choice->findData(value)));
    });
    layout->addRow(QObject::tr("Glyph"), choice);
    layout->addRow(QObject::tr("NAG number"), code);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted) model.setNag(index, code->value());
}

}

QWidget* ocdb::ui::makeBoardAnnotations(GamePreviewViewModel& model, QMenu& commands)
{
    auto* pane = new QWidget;
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(12, 12, 12, 12);
    auto* move = new QLabel(pane);
    layout->addWidget(move);
    auto* list = new QListWidget(pane);
    list->setObjectName(QStringLiteral("boardAnnotations"));
    list->setAccessibleName(QObject::tr("Annotations for this position"));
    list->setUniformItemSizes(true);
    layout->addWidget(list, 1);
    auto* buttons = new QHBoxLayout;
    layout->addLayout(buttons);
    const auto command = [&commands, pane, buttons](const QString& label) {
        auto* action = commands.addAction(label);
        auto* button = new QToolButton(pane);
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        buttons->addWidget(button);
        return action;
    };
    auto* addComment = command(QObject::tr("Add Comment…"));
    auto* addNag = command(QObject::tr("Add NAG…"));
    auto* edit = command(QObject::tr("Edit…"));
    auto* remove = command(QObject::tr("Remove"));
    buttons->addStretch();
    const auto enableActions = [=, &model] {
        const bool editable = model.editorReady() && !model.saving();
        addComment->setEnabled(editable);
        addNag->setEnabled(editable && model.ply() > 0);
        edit->setEnabled(editable && list->currentRow() >= 0);
        remove->setEnabled(edit->isEnabled());
    };
    const auto refresh = [=, &model] {
        move->setText(model.editorReady() ? model.moves().value(model.ply()) : QObject::tr("No game open"));
        const int selected = list->currentRow();
        list->clear();
        for (const auto& item : model.annotations()) {
            auto label = item.nag >= 0 ? QObject::tr("%1 (NAG %2)").arg(GamePreviewViewModel::nagLabel(item.nag)).arg(item.nag)
                : item.text.isEmpty() ? QObject::tr("Empty comment") : item.text.left(512).simplified();
            if (item.before) label = QObject::tr("Before move · %1").arg(label);
            list->addItem(label);
        }
        if (selected >= 0) list->setCurrentRow(qMin(selected, list->count() - 1));
        enableActions();
    };
    QObject::connect(&model, &GamePreviewViewModel::gameChanged, pane, refresh);
    QObject::connect(&model, &GamePreviewViewModel::positionChanged, pane, refresh);
    QObject::connect(&model, &GamePreviewViewModel::editorChanged, pane, enableActions);
    QObject::connect(list, &QListWidget::currentRowChanged, pane, enableActions);
    QObject::connect(addComment, &QAction::triggered, pane, [pane, &model] { editComment(pane, model, -1, {}); });
    QObject::connect(addNag, &QAction::triggered, pane, [pane, &model] { editNag(pane, model, -1, 1); });
    QObject::connect(edit, &QAction::triggered, pane, [=, &model] {
        const int row = list->currentRow();
        const auto items = model.annotations();
        if (row < 0 || row >= items.size()) return;
        if (items[row].nag >= 0) editNag(pane, model, row, items[row].nag);
        else editComment(pane, model, row, items[row]);
    });
    QObject::connect(list, &QListWidget::itemDoubleClicked, edit, &QAction::trigger);
    QObject::connect(remove, &QAction::triggered, pane, [list, &model] { model.removeAnnotation(list->currentRow()); });
    refresh();
    return pane;
}
