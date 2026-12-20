#pragma once

class QMenu;
class QWidget;

namespace ocdb { class GamePreviewViewModel; }

namespace ocdb::ui {

// Adds the complete game and a score sheet beside the notation of the selected line, with commands to choose a view.
void addNotationViews(QWidget* notation, GamePreviewViewModel& model, QMenu& commands);

}
