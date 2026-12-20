#pragma once

#include <QPixmap>
#include <QWidget>

#include <array>

namespace ocdb { class GamePreviewViewModel; }

namespace ocdb::ui {

class ChessboardWidget final : public QWidget {
public:
    ChessboardWidget(GamePreviewViewModel& model, QWidget* parent);

    QSize sizeHint() const override;
    int heightForWidth(int width) const override;
    void setEvaluationWidget(QWidget* widget);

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

    GamePreviewViewModel& model_;
    QWidget* evaluation_ = nullptr;
    int evaluationSpace_ = 0;
    std::array<QPixmap, 12> pieces_;
    QPoint dragPosition_;
    int dragFrom_ = -1;
    int cachedTile_ = 0;
    qreal cachedDpr_ = 0;
};

}
