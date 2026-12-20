#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

#include <thread>

namespace ocdb::services {

struct SyzygyFile {
    QString name;
    qint64 bytes;
    QByteArray sha256;
    [[nodiscard]] int pieces() const { return static_cast<int>(name.size()) - 6; }
    [[nodiscard]] bool wdl() const { return name.endsWith(u'w'); }
};

[[nodiscard]] const QList<SyzygyFile>& syzygyCatalog();

class SyzygyDownload final : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    void start(QString directory, QList<SyzygyFile> files);
    void cancel();

signals:
    void progress(const QString& file, qint64 received, qint64 total);
    void finished(const QString& message, bool cancelled);

private:
    std::jthread worker_;
};

}
