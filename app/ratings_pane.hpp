#pragma once

class QMenu;
class QWidget;

namespace ocdb { class WorkspaceViewModel; }

namespace ocdb::ui {

QWidget* makeRatingsPane(WorkspaceViewModel& workspace, QMenu& commands);

}
