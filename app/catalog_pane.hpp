#pragma once

#include <ocdb/game_catalog_view_model.hpp>

class QWidget;
class QAction;

namespace ocdb { class WorkspaceViewModel; }

namespace ocdb::ui {

QWidget* makeCatalogPane(WorkspaceViewModel& workspace, GameCatalogViewModel::Section section,
    QAction* templateAction = nullptr, QAction* normalizeAction = nullptr, QAction* crosstableAction = nullptr);

}
