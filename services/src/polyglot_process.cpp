#include <ocdb/polyglot_process.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

namespace ocdb::services {

PolyglotProcess::PolyglotProcess(QObject* parent) : QObject(parent)
{
    process_.setProcessChannelMode(QProcess::MergedChannels);
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, [this] {
        stopped_ = tr("Polyglot reached its 30-minute time limit.");
        process_.kill();
    });
    connect(&process_, &QProcess::readyReadStandardOutput, this, [this] {
        emit outputReady(QString::fromLocal8Bit(process_.readAllStandardOutput()));
    });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            complete(false, tr("Could not start Polyglot: %1").arg(process_.errorString()));
        }
    });
    connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (!stopped_.isEmpty()) {
            complete(false, stopped_);
            return;
        }
        if (status != QProcess::NormalExit || code != 0) {
            complete(false, tr("Polyglot exited with code %1. See the output below.").arg(code));
            return;
        }
        const auto generated = staging_->filePath(QStringLiteral("book.bin"));
        const auto size = QFileInfo(generated).size();
        if (size == 0 || size % 16 != 0) {
            complete(false, tr("Polyglot produced no complete book entries."));
        } else if (!QFile::rename(generated, destination_)) {
            complete(false, tr("Could not save the book. Choose a new writable filename."));
        } else {
            complete(true, tr("Created %1 book entries.").arg(size / 16));
        }
    });
}

PolyglotProcess::~PolyglotProcess()
{
    stagingWorker_.request_stop();
    if (stagingWorker_.joinable()) {
        stagingWorker_.join();
    }
    process_.disconnect(this);
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

void PolyglotProcess::build(const QString& executable, const QString& pgn, const QString& output, int plies)
{
    if (staging_) {
        return;
    }
    if (!QFileInfo(executable).isFile() || !QFileInfo(pgn).isFile() || QFileInfo::exists(output)) {
        emit finished(false, tr("Choose a Polyglot executable, an input PGN, and a new output filename."), {});
        return;
    }
    destination_ = QFileInfo(output).absoluteFilePath();
    staging_ = std::make_unique<QTemporaryDir>(QFileInfo(output).absoluteDir().filePath(QStringLiteral(".homebase-book-XXXXXX")));
    if (!staging_->isValid()) {
        complete(false, tr("Could not create staging beside the output book."));
        return;
    }
    stopped_.clear();
    emit busyChanged(true);
    const auto source = QFileInfo(pgn).absoluteFilePath();
    if (std::ranges::all_of(source, [](QChar c) { return c.unicode() < 128; })) {
        launch(executable, source, plies);
        return;
    }

    // Older Windows Polyglot builds need an ASCII filename. A relative name works in the staging directory.
    const auto copy = staging_->filePath(QStringLiteral("input.pgn"));
    try {
        stagingWorker_ = std::jthread([this, source, copy, executable, plies](std::stop_token stop) {
            QFile in(source), out(copy);
            bool ok = in.open(QIODevice::ReadOnly) && out.open(QIODevice::WriteOnly | QIODevice::NewOnly);
            while (ok && !in.atEnd() && !stop.stop_requested()) {
                const auto bytes = in.read(1024 * 1024);
                ok = !bytes.isEmpty() && out.write(bytes) == bytes.size();
            }
            ok = ok && out.flush();
            out.close();
            QMetaObject::invokeMethod(this, [this, ok, stop, executable, plies] {
                if (stop.stop_requested()) {
                    complete(false, tr("Book creation cancelled."));
                } else if (ok) {
                    launch(executable, QStringLiteral("input.pgn"), plies);
                } else {
                    complete(false, tr("Could not stage the input PGN for Polyglot."));
                }
            }, Qt::QueuedConnection);
        });
    } catch (const std::exception& error) {
        complete(false, QString::fromUtf8(error.what()));
    }
}

void PolyglotProcess::launch(const QString& executable, const QString& pgn, int plies)
{
    process_.setWorkingDirectory(staging_->path());
    process_.start(QFileInfo(executable).absoluteFilePath(), {QStringLiteral("make-book"), QStringLiteral("-pgn"),
        QDir::toNativeSeparators(pgn), QStringLiteral("-bin"), QStringLiteral("book.bin"), QStringLiteral("-min-game"),
        QStringLiteral("1"), QStringLiteral("-max-ply"), QString::number(plies)});
    timeout_.start(30 * 60 * 1000);
}

void PolyglotProcess::cancel()
{
    stagingWorker_.request_stop();
    if (process_.state() != QProcess::NotRunning) {
        stopped_ = tr("Book creation cancelled.");
        process_.kill();
    }
}

void PolyglotProcess::complete(bool ok, const QString& message)
{
    timeout_.stop();
    const auto path = ok ? destination_ : QString{};
    const auto finalMessage = message;
    staging_.reset();
    emit busyChanged(false);
    emit finished(ok, finalMessage, path);
}

}
