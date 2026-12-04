#include <ocdb/workspace_view_model.hpp>

#include <chesscore/database.hpp>
#include <chesscore/version.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <fstream>

namespace {

chesscore::PgnEncoding coreEncoding(ocdb::WorkspaceViewModel::PgnTextEncoding encoding)
{
    using Encoding = ocdb::WorkspaceViewModel::PgnTextEncoding;
    switch (encoding) {
    case Encoding::latin1:
        return chesscore::PgnEncoding::latin1;
    case Encoding::mixed_utf8_windows1252:
        return chesscore::PgnEncoding::mixed_utf8_windows1252;
    case Encoding::utf8:
        return chesscore::PgnEncoding::utf8;
    }
    return chesscore::PgnEncoding::utf8;
}

}

ocdb::WorkspaceViewModel::WorkspaceViewModel(QObject* parent)
    : QObject(parent), clipbase_(QDir::temp().filePath(QStringLiteral("Homebase-Clipbase-XXXXXX")))
{
}

ocdb::WorkspaceViewModel::~WorkspaceViewModel() = default;

QString ocdb::WorkspaceViewModel::version() const
{
    const auto version = chesscore::version();
    return QString::fromLatin1(version.data(), static_cast<qsizetype>(version.size()));
}

void ocdb::WorkspaceViewModel::openWindow(Window window)
{
    emit windowRequested(window);
}

void ocdb::WorkspaceViewModel::importPgn(const QString& source, const QString& destination, PgnTextEncoding encoding)
{
    startImport(source, destination, encoding, false);
}

void ocdb::WorkspaceViewModel::importToClipbase(const QString& source, PgnTextEncoding encoding)
{
    if (!clipbase_.isValid()) {
        emit importFinished(false, tr("Could not create the session Clipbase folder."));
        return;
    }
    startImport(source, clipbase_.filePath(QStringLiteral("batch-%1.ocdb").arg(batches_.size())), encoding, true);
}

void ocdb::WorkspaceViewModel::startImport(const QString& source, const QString& destination, PgnTextEncoding encoding, bool clipbase)
{
    if (importing_) {
        return;
    }
    try {
        importWorker_ = std::jthread([this, source, destination, encoding, clipbase](std::stop_token stop) {
            bool ok = false;
            quint64 imported = 0;
            QString message;
            try {
                const std::filesystem::path sourcePath(source.toStdWString());
                std::ifstream pgn(sourcePath, std::ios::binary);
                if (!pgn) {
                    throw std::runtime_error("Cannot open the input PGN.");
                }
                std::error_code fileSizeError;
                const auto total = std::filesystem::file_size(sourcePath, fileSizeError);
                QElapsedTimer timer;
                timer.start();
                qint64 lastUpdate = -100;
                const auto result = chesscore::import_pgn(pgn, std::filesystem::path(destination.toStdWString()),
                    coreEncoding(encoding), stop, [&](chesscore::ImportProgress update) {
                        const auto elapsed = timer.elapsed();
                        if (elapsed - lastUpdate >= 100) {
                            lastUpdate = elapsed;
                            QMetaObject::invokeMethod(this, [this, update, elapsed, size = fileSizeError ? 0 : total] {
                                emit importProgress(update.games, update.bytes, size, elapsed);
                            }, Qt::QueuedConnection);
                        }
                    });
                ok = result.has_value();
                if (result) {
                    imported = *result;
                    message = tr("Imported %1 games into %2.").arg(imported).arg(clipbase ? tr("Clipbase") : destination);
                } else {
                    message = QString::fromUtf8(result.error());
                }
            } catch (const std::exception& error) {
                message = QString::fromUtf8(error.what());
            }
            QMetaObject::invokeMethod(this, [this, ok, message, stop, clipbase, imported, destination] {
                if (ok && clipbase) {
                    batches_.push_back({std::filesystem::path(destination.toStdWString()), imported});
                    clipbaseGames_ += imported;
                    emit clipbaseChanged(clipbaseGames_);
                }
                importing_ = false;
                emit importingChanged(false);
                emit importFinished(ok, !ok && stop.stop_requested() ? tr("Import cancelled.") : message);
                if (ok && clipbase) {
                    openWindow(Window::Database);
                }
            }, Qt::QueuedConnection);
        });
        importing_ = true;
        emit jobStarted(tr("Importing %1").arg(QFileInfo(source).fileName()));
        emit importingChanged(true);
    } catch (const std::exception& error) {
        emit importFinished(false, QString::fromUtf8(error.what()));
    }
}

void ocdb::WorkspaceViewModel::saveClipbase(const QString& destination)
{
    writeClipbase(destination, false);
}

void ocdb::WorkspaceViewModel::exportClipbase(const QString& destination)
{
    writeClipbase(destination, true);
}

void ocdb::WorkspaceViewModel::writeClipbase(const QString& destination, bool asPgn)
{
    if (importing_ || batches_.empty()) {
        return;
    }
    std::vector<std::filesystem::path> sources;
    for (const auto& batch : batches_) {
        sources.push_back(batch.path);
    }
    try {
        importWorker_ = std::jthread([this, sources = std::move(sources), destination, asPgn](std::stop_token stop) {
            const std::filesystem::path target(destination.toStdWString());
            const auto result = asPgn ? chesscore::export_databases(sources, target, stop) : chesscore::save_databases(sources, target, stop);
            QMetaObject::invokeMethod(this, [this, result, destination] {
                importing_ = false;
                emit importingChanged(false);
                emit clipbaseOutputFinished(result.has_value(), result ? tr("Wrote %1 games to %2.").arg(*result).arg(destination)
                    : QString::fromUtf8(result.error()));
            }, Qt::QueuedConnection);
        });
        importing_ = true;
        emit jobStarted(asPgn ? tr("Exporting Clipbase PGN…") : tr("Saving Clipbase database…"));
        emit importingChanged(true);
    } catch (const std::exception& error) {
        emit clipbaseOutputFinished(false, QString::fromUtf8(error.what()));
    }
}

void ocdb::WorkspaceViewModel::loadClipbasePage(quint64 first)
{
    const auto request = ++pageRequest_;
    pageWorker_.request_stop();
    pageWorker_ = std::jthread([this, batches = batches_, first, request](std::stop_token stop) {
        QList<QStringList> rows;
        QString error;
        auto offset = first;
        for (const auto& batch : batches) {
            if (stop.stop_requested()) {
                return;
            }
            if (offset >= batch.games) {
                offset -= batch.games;
                continue;
            }
            const auto found = chesscore::game_headers(batch.path, offset, static_cast<std::uint32_t>(pageSize - rows.size()));
            if (!found) {
                error = QString::fromUtf8(found.error());
                break;
            }
            for (const auto& game : *found) {
                rows.push_back({QString::fromUtf8(game.white), QString::fromUtf8(game.black), QString::fromUtf8(game.result),
                    QString::fromUtf8(game.event), QString::fromUtf8(game.date)});
            }
            offset = 0;
            if (rows.size() == static_cast<qsizetype>(pageSize)) {
                break;
            }
        }
        QMetaObject::invokeMethod(this, [this, first, request, rows = std::move(rows), error] {
            if (request == pageRequest_) {
                emit clipbasePageReady(first, rows, error);
            }
        }, Qt::QueuedConnection);
    });
}

void ocdb::WorkspaceViewModel::cancelImport()
{
    importWorker_.request_stop();
}
