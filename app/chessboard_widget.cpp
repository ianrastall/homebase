#include "chessboard_widget.hpp"

#include <ocdb/game_preview_view_model.hpp>

#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSvgRenderer>

#include <algorithm>
#include <string_view>

namespace {

constexpr std::string_view pieces = "PNBRQKpnbrqk";

struct Geometry {
    QRect frame;
    QPoint grid;
    int tile;
    int rim;
};

Geometry boardGeometry(int width, int height, int leadingSpace)
{
    const auto span = std::min(width - leadingSpace, height);
    const int rim = std::clamp(span / 25, 14, 36);
    const int tile = std::max(0, (span - 2 * rim) / 8);
    const int outer = tile * 8 + 2 * rim;
    const QRect frame((width - outer + leadingSpace) / 2, (height - outer) / 2, outer, outer);
    return {frame, frame.topLeft() + QPoint(rim, rim), tile, rim};
}

}

ocdb::ui::ChessboardWidget::ChessboardWidget(GamePreviewViewModel& model, QWidget* parent)
    : ChessboardWidget({[&model] { return model.position(); },
        [&model](int from, int to, char promotion) { return model.playMove(from, to, promotion); }}, parent)
{
    connect(&model, &GamePreviewViewModel::gameChanged, this, &ChessboardWidget::refresh);
    connect(&model, &GamePreviewViewModel::positionChanged, this, &ChessboardWidget::refresh);
}

ocdb::ui::ChessboardWidget::ChessboardWidget(Source source, QWidget* parent)
    : QWidget(parent), source_(std::move(source))
{
    QSizePolicy sizing(QSizePolicy::Expanding, QSizePolicy::Expanding);
    sizing.setHeightForWidth(true);
    setSizePolicy(sizing);
    setMinimumSize(160, 160);
    setAccessibleName(tr("Chess board"));
}

void ocdb::ui::ChessboardWidget::refresh()
{
    cancelDrag();
    const auto* position = source_.position();
    setAccessibleDescription(position ? position->whiteToMove ? tr("White to move") : tr("Black to move") : QString{});
    layoutEvaluation();
    update();
}

QSize ocdb::ui::ChessboardWidget::sizeHint() const { return {320 + evaluationSpace_, 320}; }
int ocdb::ui::ChessboardWidget::heightForWidth(int width) const { return width - evaluationSpace_; }

void ocdb::ui::ChessboardWidget::setEvaluationWidget(QWidget* widget)
{
    evaluation_ = widget;
    evaluation_->setParent(this);
    evaluationSpace_ = evaluation_->width() + 8;
    setMinimumWidth(160 + evaluationSpace_);
    layoutEvaluation();
}

void ocdb::ui::ChessboardWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    layoutEvaluation();
}

void ocdb::ui::ChessboardWidget::layoutEvaluation()
{
    if (!evaluation_) return;
    const auto frame = boardGeometry(width(), height(), evaluationSpace_).frame;
    evaluation_->setGeometry(frame.left() - evaluationSpace_, frame.top(), evaluation_->width(), frame.height());
    evaluation_->setVisible(source_.position() != nullptr);
}

void ocdb::ui::ChessboardWidget::cachePieces(int tile)
{
    const auto dpr = devicePixelRatioF();
    if (tile == cachedTile_ && dpr == cachedDpr_) return;
    cachedTile_ = tile;
    cachedDpr_ = dpr;
    const auto size = qRound(tile * dpr);
    for (std::size_t i = 0; i < pieces_.size(); ++i) {
        const auto side = i < 6 ? u'w' : u'b';
        const auto kind = static_cast<char16_t>(pieces[i % 6]);
        QSvgRenderer svg(QStringLiteral(":/merida/%1%2.svg").arg(QChar(side), QChar(kind)));
        auto& pixmap = pieces_[i];
        pixmap = QPixmap(size, size);
        pixmap.setDevicePixelRatio(dpr);
        pixmap.fill(Qt::transparent); // titania-style: allow TIT003 Keep the alpha channel of the Merida SVGs.
        QPainter painter(&pixmap);
        const auto inset = tile / 20.0;
        svg.render(&painter, QRectF(inset, inset, tile - 2 * inset, tile - 2 * inset));
    }
}

void ocdb::ui::ChessboardWidget::paintEvent(QPaintEvent*)
{
    const auto* position = source_.position();
    if (!position) return;
    const auto [frame, grid, tile, rim] = boardGeometry(width(), height(), evaluationSpace_);
    if (tile == 0) return;
    cachePieces(tile);
    const QColor light(156, 177, 189); // titania-style: allow TIT003 Muted-blue board square requested for Homebase.
    const QColor dark(96, 123, 143); // titania-style: allow TIT003 Muted-blue board square requested for Homebase.
    const QColor border(38, 57, 71); // titania-style: allow TIT003 Muted-blue board frame requested for Homebase.
    const auto ink = palette().color(QPalette::Text);
    const auto accent = palette().color(QPalette::Highlight);
    QPainter painter(this);
    painter.fillRect(frame, border);
    painter.setPen(border.lighter(160));
    painter.drawRect(frame.adjusted(0, 0, -1, -1));
    for (int rank = 0; rank < 8; ++rank) {
        for (int file = 0; file < 8; ++file) {
            const int square = rank * 8 + file;
            const QRect cell(grid.x() + file * tile, grid.y() + (7 - rank) * tile, tile, tile);
            painter.fillRect(cell, (rank + file) % 2 ? light : dark);
            if (position->from == square || position->to == square || dragFrom_ == square) {
                painter.setPen(QPen(accent, std::max(2, tile / 16)));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(cell.adjusted(2, 2, -2, -2));
            }
            if (dragFrom_ == square) continue;
            const auto piece = pieces.find(position->pieces.at(square));
            if (piece != std::string_view::npos) painter.drawPixmap(cell, pieces_[piece]);
        }
    }

    painter.setPen(ink);
    auto labels = font();
    labels.setPixelSize(std::clamp(rim * 2 / 3, 9, 22));
    painter.setFont(labels);
    const int edge = tile * 8;
    for (int i = 0; i < 8; ++i) {
        const auto rank = QString::number(8 - i);
        const QString file(QChar(static_cast<char16_t>(u'a' + i)));
        const int x = grid.x() + tile * i;
        const int y = grid.y() + tile * i;
        painter.drawText(QRect(frame.x(), y, rim, tile), Qt::AlignCenter, rank);
        painter.drawText(QRect(grid.x() + edge, y, rim, tile), Qt::AlignCenter, rank);
        painter.drawText(QRect(x, frame.y(), tile, rim), Qt::AlignCenter, file);
        painter.drawText(QRect(x, grid.y() + edge, tile, rim), Qt::AlignCenter, file);
    }
    if (dragFrom_ >= 0) {
        const auto piece = pieces.find(position->pieces.at(dragFrom_));
        if (piece != std::string_view::npos) painter.drawPixmap(
            QRect(dragPosition_ - QPoint(tile / 2, tile / 2), QSize(tile, tile)), pieces_[piece]);
    }
}

int ocdb::ui::ChessboardWidget::squareAt(QPoint point) const
{
    const auto geometry = boardGeometry(width(), height(), evaluationSpace_);
    const auto delta = point - geometry.grid;
    const auto tile = geometry.tile;
    if (!QRect(QPoint{}, QSize(8 * tile, 8 * tile)).contains(delta)) return -1;
    return (7 - delta.y() / tile) * 8 + delta.x() / tile;
}

void ocdb::ui::ChessboardWidget::mousePressEvent(QMouseEvent* event)
{
    const auto* position = source_.position();
    const int square = squareAt(event->position().toPoint());
    if (event->button() != Qt::LeftButton || !position || square < 0) return;
    const auto piece = pieces.find(position->pieces.at(square));
    if (piece == std::string_view::npos || (piece < 6) != position->whiteToMove) return;
    dragFrom_ = square;
    dragPosition_ = event->position().toPoint();
    setCursor(Qt::ClosedHandCursor);
    update();
}

void ocdb::ui::ChessboardWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (dragFrom_ < 0) return;
    dragPosition_ = event->position().toPoint();
    update();
}

void ocdb::ui::ChessboardWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || dragFrom_ < 0) return;
    const int from = dragFrom_;
    const int to = squareAt(event->position().toPoint());
    cancelDrag();
    if (to < 0 || to == from) return;
    if (source_.play(from, to, '\0') != GamePreviewViewModel::MoveResult::promotionRequired) return;

    QMenu promote(this);
    const auto choice = [&promote](const QString& piece, char code) {
        promote.addAction(piece)->setData(static_cast<int>(code));
    };
    choice(tr("Queen"), 'q');
    choice(tr("Rook"), 'r');
    choice(tr("Bishop"), 'b');
    choice(tr("Knight"), 'n');
    if (auto* selected = promote.exec(event->globalPosition().toPoint())) {
        source_.play(from, to, static_cast<char>(selected->data().toInt()));
    }
}

void ocdb::ui::ChessboardWidget::cancelDrag()
{
    if (dragFrom_ < 0) return;
    dragFrom_ = -1;
    unsetCursor();
    update();
}
