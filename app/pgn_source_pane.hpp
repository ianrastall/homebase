#pragma once

class QMainWindow;
class QMenu;
class QWidget;

namespace ocdb {
class PgnSourceViewModel;
class WorkspaceViewModel;
}

namespace ocdb::ui {

struct PgnSourcePanes {
    QWidget* games;
    QWidget* source;
    QWidget* board;
    QWidget* tags;
    QWidget* values;
    QWidget* problems;
};

struct PgnSourceMenus {
    QMenu& file; // Receives its commands before the ones it has.
    QMenu& edit;
    QMenu& game;
    QMenu& annotations;
    QMenu& tools;
};

PgnSourcePanes makePgnSourcePanes(PgnSourceViewModel& model, WorkspaceViewModel& workspace, QMainWindow& window, const PgnSourceMenus& menus);

// False when unsaved edits should stay, or while the file is being saved.
bool confirmDiscardSourceEdits(PgnSourceViewModel& model, QMainWindow& window);

}
