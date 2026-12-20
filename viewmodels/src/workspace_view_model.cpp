#include <ocdb/workspace_view_model.hpp>

#include <ocdb/game_preview_view_model.hpp>

#include "session_data.hpp"

#include <chesscore/database.hpp>
#include <chesscore/game_editor.hpp>
#include <chesscore/version.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLocale>
#include <QTimer>
#include <algorithm>
#include <fstream>
#include <sstream>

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

QString ocdb::WorkspaceViewModel::version()
{
    const auto version = chesscore::version();
    return QString::fromLatin1(version.data(), static_cast<qsizetype>(version.size()));
}

void ocdb::WorkspaceViewModel::openWindow(Window window)
{
    emit windowRequested(window);
}

// The window exists once it is open, so it receives the files.
void ocdb::WorkspaceViewModel::openPgnSource(const QString& file)
{
    openWindow(Window::PgnSource);
    emit pgnSourceRequested(file);
}

void ocdb::WorkspaceViewModel::openInPgnTools(const QStringList& files)
{
    openWindow(Window::PgnTools);
    emit pgnToolsRequested(files);
}

void ocdb::WorkspaceViewModel::importPgn(const QString& source, const QString& destination, PgnTextEncoding encoding)
{
    startImport(source, destination, encoding, false);
}

void ocdb::WorkspaceViewModel::importToClipbase(const QString& source, PgnTextEncoding encoding)
{
    if (!session_->isValid()) {
        emit importFinished(false, tr("Could not create the session Clipbase folder."));
        return;
    }
    startImport(source, session_->filePath(QStringLiteral("batch-%1.ocdb").arg(batches_.size())), encoding, true);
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
                    appendClipbaseBatch(destination, imported);
                }
                importing_ = false;
                emit importingChanged(false);
                emit importFinished(ok, !ok && stop.stop_requested() ? tr("Import cancelled.") : message);
                if (ok && clipbase) {
                    showClipbase();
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

void ocdb::WorkspaceViewModel::appendClipbaseBatch(const QString& destination, quint64 games)
{
    batches_.push_back({std::filesystem::path(destination.toStdWString()), games});
    clipbaseGames_ += games;
    emit clipbaseChanged(clipbaseGames_);
}

void ocdb::WorkspaceViewModel::queueTournamentGames(const QString& run, const QByteArray& pgn, int games)
{
    if (pgn.isEmpty() || games <= 0) return;
    if (!tournamentPgn_.empty() && tournamentPgn_.back().run == run) {
        tournamentPgn_.back().text += pgn;
        tournamentPgn_.back().games += games;
    } else tournamentPgn_.push_back({run, pgn, games});
    if (tournamentImportScheduled_) return;
    tournamentImportScheduled_ = true;
    QTimer::singleShot(240, this, [this] {
        tournamentImportScheduled_ = false;
        importTournamentGames();
    });
}

void ocdb::WorkspaceViewModel::importTournamentGames()
{
    storeUnsavedGames();
    if (importing_ || tournamentImportScheduled_ || tournamentPgn_.empty()) return;
    auto pending = std::move(tournamentPgn_.front());
    tournamentPgn_.pop_front();
    const auto run = pending.run;
    if (!session_->isValid()) {
        emit tournamentGamesImported(run, 0, tr("Could not create the session Clipbase folder."));
        return;
    }
    const auto destination = session_->filePath(QStringLiteral("batch-%1.ocdb").arg(batches_.size()));
    try {
        importWorker_ = std::jthread([this, pending = std::move(pending), destination](std::stop_token stop) {
            QString error;
            quint64 count = 0;
            try {
                std::istringstream stream(pending.text.toStdString());
                const auto result = chesscore::import_pgn(stream, std::filesystem::path(destination.toStdWString()),
                    chesscore::PgnEncoding::utf8, stop);
                if (result) count = *result;
                else error = QString::fromUtf8(result.error());
            } catch (const std::exception& problem) {
                error = QString::fromUtf8(problem.what());
            }
            QMetaObject::invokeMethod(this, [this, run = pending.run, error, count, destination] {
                if (error.isEmpty()) appendClipbaseBatch(destination, count);
                importing_ = false;
                emit importingChanged(false);
                emit importFinished(error.isEmpty(), error.isEmpty()
                    ? tr("Imported %1 tournament games into Clipbase.").arg(count) : error);
                emit tournamentGamesImported(run, static_cast<int>(count), error);
                if (error.isEmpty()) refreshTournamentClipbase();
            }, Qt::QueuedConnection);
        });
        importing_ = true;
        emit jobStarted(tr("Importing completed tournament games…"));
        emit importingChanged(true);
    } catch (const std::exception& error) {
        emit tournamentGamesImported(run, 0, QString::fromUtf8(error.what()));
        QTimer::singleShot(0, this, &WorkspaceViewModel::importTournamentGames);
    }
}

void ocdb::WorkspaceViewModel::copyBoard()
{
    if (boardGame_->restoring()) return;
    if (boardGame_->saving()) return; // Its end starts the delay again.
    QElapsedTimer timer;
    timer.start();
    const auto state = boardGame_->unsavedState();
    boardCopyDelay_.setInterval(static_cast<int>(std::clamp<qint64>(timer.elapsed() * 50, 1000, 60'000)));
    if (!state.isEmpty()) session_->write(SessionStore::Part::board, state);
    else if (boardCopied_) session_->remove(SessionStore::Part::board);
    boardCopied_ = !state.isEmpty();
}

void ocdb::WorkspaceViewModel::keepSession()
{
    copyBoard();
    session_->flush();
    session_->setKept(true);
}

QString ocdb::WorkspaceViewModel::earlierSession() const
{
    if (earlier_.empty()) return {};
    const auto& session = earlier_.front();
    QStringList work;
    quint64 games = 0;
    for (const auto& batch : session.clipbase) games += batch.games;
    if (games != 0) work << tr("%1 Clipbase games").arg(QLocale().toString(games));
    if (!session.board.isEmpty()) work << (session.boardTitle.isEmpty() ? tr("a game on the Board") : tr("%1 on the Board").arg(session.boardTitle));
    if (!session.source.isEmpty()) work << tr("changes to %1").arg(QFileInfo(session.sourceFile).fileName());
    return tr("Homebase closed before this work was saved: %1.").arg(work.join(QStringLiteral(", ")));
}

void ocdb::WorkspaceViewModel::restoreEarlierSession()
{
    if (earlier_.empty()) return;
    const auto session = std::move(earlier_.front());
    earlier_.erase(earlier_.begin());
    for (const auto& batch : session.clipbase) batches_.push_back({batch.path, batch.games}), clipbaseGames_ += batch.games;
    if (!session.clipbase.empty()) {
        emit clipbaseChanged(clipbaseGames_);
        showClipbase();
    }
    if (!session.board.isEmpty()) {
        session_->write(SessionStore::Part::board, session.board);
        boardCopied_ = true;
        boardGame_->restoreUnsaved(session.board);
        openWindow(Window::Board);
    }
    if (!session.source.isEmpty()) {
        openWindow(Window::PgnSource);
        emit pgnSourceRestoreRequested(session.source);
    }
    session_->adopt(session);
    emit earlierSessionChanged();
}

void ocdb::WorkspaceViewModel::discardEarlierSession()
{
    if (earlier_.empty()) return;
    auto session = std::move(earlier_.front());
    earlier_.erase(earlier_.begin());
    session_->discard(std::move(session));
    emit earlierSessionChanged();
}

void ocdb::WorkspaceViewModel::storeUnsavedGames()
{
    if (importing_ || unsavedGames_.empty() || !session_->isValid()) return;
    const auto board = session_data::readBoard(unsavedGames_.front());
    unsavedGames_.pop_front();
    if (!board) return;
    const auto destination = session_->filePath(QStringLiteral("batch-%1.ocdb").arg(batches_.size()));
    startDatabaseJob(tr("Adding a restored game to Clipbase…"), tr("Could not restore the game from the Board."), tr("The game from the Board was not restored."),
        [this, board = *board, destination](std::stop_token, const auto&) -> std::function<QString()> {
            const auto stored = chesscore::store_unsaved_game({board.original.toStdString(), board.edited.toStdString()},
                std::filesystem::path(destination.toStdWString()));
            if (!stored) throw std::runtime_error(stored.error());
            return [this, title = board.title, destination] {
                appendClipbaseBatch(destination, 1);
                copyBoard();
                showClipbase();
                return tr("%1 has changed in its database. The unsaved version is the last game in Clipbase.").arg(title);
            };
        });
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
            bool ok = false;
            quint64 written = 0;
            QString message;
            try {
                const std::filesystem::path target(destination.toStdWString());
                const auto result = asPgn ? chesscore::export_databases(sources, target, stop, true) : chesscore::save_databases(sources, target, stop);
                ok = result.has_value();
                written = result.value_or(0);
                message = result ? tr("Wrote %1 games to %2.").arg(*result).arg(destination) : QString::fromUtf8(result.error());
            } catch (const std::exception& error) {
                message = QString::fromUtf8(error.what());
            }
            QMetaObject::invokeMethod(this, [this, ok, written, message, stop, destination, asPgn] {
                importing_ = false;
                emit importingChanged(false);
                if (ok && !asPgn) emit databaseReady(destination, written);
                emit clipbaseOutputFinished(ok, !ok && stop.stop_requested() ? tr("Operation cancelled.") : message);
            }, Qt::QueuedConnection);
        });
        importing_ = true;
        emit jobStarted(asPgn ? tr("Exporting Clipbase PGN…") : tr("Saving Clipbase database…"));
        emit importingChanged(true);
    } catch (const std::exception& error) {
        emit clipbaseOutputFinished(false, QString::fromUtf8(error.what()));
    }
}

void ocdb::WorkspaceViewModel::cancelImport()
{
    importWorker_.request_stop();
}
