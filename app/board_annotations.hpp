#pragma once

#include <QString>

#include <functional>

class QMenu;
class QWidget;

namespace ocdb { class GamePreviewViewModel; }

namespace ocdb::ui {

// Asks for the text of a comment. `apply` returns what is wrong with it, or nothing.
void editCommentText(QWidget* parent, const QString& title, const QString& text, const std::function<QString(const QString&)>& apply);

QWidget* makeBoardAnnotations(GamePreviewViewModel& model, QMenu& commands);

}
