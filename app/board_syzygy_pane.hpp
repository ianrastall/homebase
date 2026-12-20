#pragma once

class QMenu;
class QWidget;

namespace ocdb { class BoardSyzygyViewModel; }

namespace ocdb::ui {

QWidget* makeBoardSyzygyPane(BoardSyzygyViewModel& model, QMenu& menu, QWidget& window);

}
