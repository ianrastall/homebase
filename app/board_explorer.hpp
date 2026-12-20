#pragma once

class QWidget;
namespace ocdb { class GamePreviewViewModel; }

namespace ocdb::ui {
QWidget* makeBoardExplorer(GamePreviewViewModel& board);
}
