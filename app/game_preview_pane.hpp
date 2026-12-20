#pragma once

#include <QString>

class QWidget;
class QLabel;
namespace ocdb { class GamePreviewViewModel; }

namespace ocdb::ui {

class ChessboardWidget;

struct GamePreviewPanes {
    QWidget* board;
    QWidget* notation;
    ChessboardWidget* chessboard;
};

GamePreviewPanes makeGamePreviewPanes(GamePreviewViewModel& model, const QString& emptyText, QLabel* boardStatus = nullptr);

}
