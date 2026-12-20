#pragma once

#include <QFont>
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

// The fixed-width font for moves.
QFont notationFont(QFont font);

GamePreviewPanes makeGamePreviewPanes(GamePreviewViewModel& model, const QString& emptyText, QLabel* boardStatus = nullptr);

}
