#include <ocdb/syzygy_files.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStorageInfo>
#include <QTimer>

#include <functional>
#include <numeric>
#include <utility>

namespace ocdb::services {
namespace {

QUrl downloadUrl(const SyzygyFile& file)
{
    QString directory;
    if (file.pieces() == 7) {
        const auto first = file.name.indexOf(u'v');
        directory = QStringLiteral("7/%1v%2_%3").arg(first).arg(7 - first)
            .arg(file.name.contains(u'P') ? QStringLiteral("pawnful") : QStringLiteral("pawnless"));
    } else {
        directory = (file.pieces() == 6 ? QStringLiteral("6-") : QStringLiteral("3-4-5-")) +
            (file.wdl() ? QStringLiteral("wdl") : QStringLiteral("dtz"));
    }
    return QUrl(QStringLiteral("https://tablebase.lichess.ovh/tables/standard/%1/%2").arg(directory, file.name));
}

QString downloadFile(QNetworkAccessManager& network, const QString& path, const SyzygyFile& file,
    std::stop_token stop, const std::function<void(qint64)>& progress)
{
    if (QFileInfo::exists(path)) return SyzygyDownload::tr("%1 already exists. Refresh the folder and try again.").arg(file.name);
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly)) return SyzygyDownload::tr("Could not write %1. %2").arg(file.name, output.errorString());
    QNetworkRequest request(downloadUrl(file));
    request.setTransferTimeout(30'000);
    request.setRawHeader("Accept-Encoding", "identity");
    auto* reply = network.get(request);
    reply->setReadBufferSize(1024 * 1024);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 received = 0;
    QElapsedTimer report;
    report.start();
    QString error;
    QEventLoop loop;
    QTimer cancellation;
    QObject::connect(&cancellation, &QTimer::timeout, reply, [&] { if (stop.stop_requested()) reply->abort(); });
    const auto drain = [&] {
        while (reply->bytesAvailable() > 0 && !stop.stop_requested() && error.isEmpty()) {
            const auto block = reply->read(128 * 1024);
            if (block.isEmpty()) break;
            if (received + block.size() > file.bytes) error = SyzygyDownload::tr("%1 exceeds its published size.").arg(file.name);
            else if (output.write(block) != block.size()) error = SyzygyDownload::tr("Could not write %1. %2").arg(file.name, output.errorString());
            if (!error.isEmpty()) break;
            received += block.size();
            hash.addData(block);
        }
        if (report.elapsed() >= 100) { progress(received); report.restart(); }
        if ((!error.isEmpty() || stop.stop_requested()) && !reply->isFinished()) reply->abort();
    };
    QObject::connect(reply, &QIODevice::readyRead, &loop, drain);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    cancellation.start(50);
    if (!reply->isFinished()) loop.exec();
    drain();
    if (!stop.stop_requested() && error.isEmpty() && reply->error() != QNetworkReply::NoError)
        error = SyzygyDownload::tr("Could not download %1. %2").arg(file.name, reply->errorString());
    delete reply;
    if (stop.stop_requested() || !error.isEmpty()) return error;
    if (received != file.bytes || hash.result() != file.sha256)
        return SyzygyDownload::tr("%1 failed its size or SHA-256 check.").arg(file.name);
    if (QFileInfo::exists(path) || !output.commit())
        return SyzygyDownload::tr("Could not save %1. Check the destination folder and refresh the file list.").arg(file.name);
    progress(received);
    return {};
}

}

const QList<SyzygyFile>& syzygyCatalog()
{
    static const auto files = [] {
        QFile catalog(QStringLiteral(":/syzygy/syzygy.tsv"));
        if (!catalog.open(QIODevice::ReadOnly)) return QList<SyzygyFile>{};
        QList<SyzygyFile> entries;
        while (!catalog.atEnd()) {
            const auto fields = catalog.readLine().trimmed().split('\t');
            if (fields.size() == 3) entries.append({QString::fromLatin1(fields[0]), fields[1].toLongLong(), QByteArray::fromHex(fields[2])});
        }
        return entries;
    }();
    return files;
}

void SyzygyDownload::start(QString directory, QList<SyzygyFile> files)
{
    try {
        worker_ = std::jthread([this, directory = std::move(directory), files = std::move(files)](std::stop_token stop) {
            const qint64 total = std::accumulate(files.cbegin(), files.cend(), qint64{0},
                [](qint64 sum, const SyzygyFile& file) { return sum + file.bytes; });
            QString error;
            qint64 completed = 0;
            if (!QDir().mkpath(directory)) error = tr("Could not create the tablebase folder.");
            const QStorageInfo storage(directory);
            if (error.isEmpty() && storage.isReady() && storage.bytesAvailable() < total)
                error = tr("There is not enough free space for the selected files.");
            QNetworkAccessManager network;
            for (const auto& file : files) {
                if (!error.isEmpty() || stop.stop_requested()) break;
                const auto report = [this, &file, completed, total](qint64 received) {
                    QMetaObject::invokeMethod(this, [this, name = file.name, bytes = completed + received, total] {
                        emit progress(name, bytes, total);
                    }, Qt::QueuedConnection);
                };
                report(0);
                error = downloadFile(network, QDir(directory).filePath(file.name), file, stop, report);
                completed += file.bytes;
            }
            QMetaObject::invokeMethod(this, [this, error = std::move(error), cancelled = stop.stop_requested()] {
                emit finished(error, cancelled);
            }, Qt::QueuedConnection);
        });
    } catch (const std::exception& error) {
        emit finished(QString::fromUtf8(error.what()), false);
    }
}

void SyzygyDownload::cancel() { worker_.request_stop(); }

}
