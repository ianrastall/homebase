#pragma once

class QMenu;
class QWidget;

namespace ocdb { class GamePreviewViewModel; }

namespace ocdb::ui {

QWidget* makeBoardAnnotations(GamePreviewViewModel& model, QMenu& commands);

}
