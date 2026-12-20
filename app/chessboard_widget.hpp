#pragma once

#include <ocdb/game_preview_view_model.hpp>

#include <QPixmap>
#include <QWidget>

#include <array>
#include <functional>

namespace ocdb::ui {

class ChessboardWidget final : public QWidget {
public:
    struct Source {
        std::function<const PreviewBoardPosition*()> position;
        std::function<GamePreviewViewModel::MoveResult(int from, int to, char promotion)> play;
    };

    // Call refresh() when the position changes.
    ChessboardWidget(Source source, QWidget* parent);
    ChessboardWidget(GamePreviewViewModel& model, QWidget* parent);

    QSize sizeHint() const override;
    int heightForWidth(int width) const override;
    void setEvaluationWidget(QWidget* widget);
    void refresh();

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void cancelDrag();
    void cachePieces(int tile);
    void layoutEvaluation();
    int squareAt(QPoint point) const;

    Source source_;
    QWidget* evaluation_ = nullptr;
    int evaluationSpace_ = 0;
    std::array<QPixmap, 12> pieces_;
    QPoint dragPosition_;
    int dragFrom_ = -1;
    int cachedTile_ = 0;
    qreal cachedDpr_ = 0;
};

}
