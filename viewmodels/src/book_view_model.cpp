#include <ocdb/book_view_model.hpp>

#include <chesscore/polyglot.hpp>

namespace ocdb {

void BookViewModel::lookup(const QString& path, const QString& fen)
{
    if (busy_) {
        return;
    }
    try {
        worker_ = std::jthread([this, path, fen] {
            auto result = chesscore::polyglot_moves(std::filesystem::path(path.toStdWString()), fen.toStdString());
            QMetaObject::invokeMethod(this, [this, path, result = std::move(result)] {
                busy_ = false;
                emit busyChanged(false);
                if (result) {
                    QList<BookMoveRow> moves;
                    for (const auto& move : result->moves) {
                        moves.push_back({QString::fromUtf8(move.san), QString::fromUtf8(move.next_fen), move.weight, move.learn});
                    }
                    emit positionReady(path, QString::fromUtf8(result->fen), result->entries, moves);
                } else {
                    emit finished(false, QString::fromUtf8(result.error()));
                }
            }, Qt::QueuedConnection);
        });
        busy_ = true;
        emit busyChanged(true);
    } catch (const std::exception& error) {
        emit finished(false, QString::fromUtf8(error.what()));
    }
}

void BookViewModel::exportSurvey(const QString& path, const QString& fen, const QString& destination, unsigned plies)
{
    if (busy_) {
        return;
    }
    try {
        worker_ = std::jthread([this, path, fen, destination, plies](std::stop_token stop) {
            const auto result = chesscore::export_polyglot_survey(std::filesystem::path(path.toStdWString()), fen.toStdString(),
                std::filesystem::path(destination.toStdWString()), plies, stop);
            QMetaObject::invokeMethod(this, [this, result] {
                busy_ = false;
                emit busyChanged(false);
                emit finished(result.has_value(), result ? tr("Exported a PGN survey with %1 moves.").arg(*result)
                    : QString::fromUtf8(result.error()));
            }, Qt::QueuedConnection);
        });
        busy_ = true;
        emit busyChanged(true);
    } catch (const std::exception& error) {
        emit finished(false, QString::fromUtf8(error.what()));
    }
}

void BookViewModel::cancel()
{
    worker_.request_stop();
}

}
