#pragma once

class QMenu;
class QWidget;

namespace ocdb { class BoardAnalysisViewModel; }

namespace ocdb::ui {

QWidget* makeBoardAnalysisPane(BoardAnalysisViewModel& model, QMenu& menu);
QWidget* makeEvaluationBar(BoardAnalysisViewModel& model);

}
