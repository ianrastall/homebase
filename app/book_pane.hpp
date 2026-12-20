#pragma once

class QWidget;
namespace ocdb { class GamePreviewViewModel; }

namespace ocdb::ui {

struct BookPanes {
    QWidget* browser;
    QWidget* tools;
};

BookPanes makeBookPanes(QWidget* owner);
QWidget* makeBoardSurveyPane(GamePreviewViewModel& game);

}
