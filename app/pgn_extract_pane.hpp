#pragma once

class QMenu;
class QWidget;

namespace ocdb { class PgnExtractViewModel; class WorkspaceViewModel; }

namespace ocdb::ui {

struct PgnExtractPanes {
    QWidget* files;
    QWidget* options;
};

PgnExtractPanes makePgnExtractPanes(PgnExtractViewModel& model, WorkspaceViewModel& workspace, QMenu& commands);

}
