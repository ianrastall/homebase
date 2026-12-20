#pragma once

class QMenu;
class QWidget;

namespace ocdb { class WorkspaceViewModel; }

namespace ocdb::ui {

QWidget* makeCrosstablePane(WorkspaceViewModel& workspace, QMenu& commands);

}
