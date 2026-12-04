#pragma once

#include <QObject>
#include <QStringList>

#include <thread>

namespace ocdb {

struct BookMoveRow {
    QString san;
    QString nextFen;
    quint16 weight;
    quint32 learn;
};

class BookViewModel final : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    void lookup(const QString& path, const QString& fen);
    void exportSurvey(const QString& path, const QString& fen, const QString& destination, unsigned plies);
    void cancel();

signals:
    void busyChanged(bool busy);
    void positionReady(const QString& path, const QString& fen, quint64 entries, const QList<BookMoveRow>& moves);
    void finished(bool ok, const QString& text);

private:
    bool busy_ = false;
    std::jthread worker_;
};

}
