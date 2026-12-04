#pragma once

#include <ocdb/workspace_view_model.hpp>

class QMainWindow;

namespace ocdb::ui {

void buildWindow(QMainWindow& window, WorkspaceViewModel::Window kind, WorkspaceViewModel& viewModel);

}
