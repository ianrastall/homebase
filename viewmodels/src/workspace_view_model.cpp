#include <ocdb/workspace_view_model.hpp>

#include <chesscore/database.hpp>
#include <chesscore/version.hpp>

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
    if (importing_) {
        return;
    }
    try {
        importWorker_ = std::jthread([this, source, destination, encoding](std::stop_token stop) {
            bool ok = false;
            QString message;
            try {
                std::ifstream pgn(std::filesystem::path(source.toStdWString()), std::ios::binary);
                if (!pgn) {
                    throw std::runtime_error("Cannot open the input PGN.");
                }
                const auto result = chesscore::import_pgn(pgn, std::filesystem::path(destination.toStdWString()),
                    coreEncoding(encoding), stop);
                ok = result.has_value();
                message = ok ? tr("Imported %1 games into %2.").arg(*result).arg(destination)
                             : QString::fromUtf8(result.error());
            } catch (const std::exception& error) {
                message = QString::fromUtf8(error.what());
            }
            QMetaObject::invokeMethod(this, [this, ok, message, stop] {
                importing_ = false;
                emit importingChanged(false);
                emit importFinished(ok, !ok && stop.stop_requested() ? tr("Import cancelled.") : message);
            }, Qt::QueuedConnection);
        });
        importing_ = true;
        emit importingChanged(true);
    } catch (const std::exception& error) {
        emit importFinished(false, QString::fromUtf8(error.what()));
    }
}

void ocdb::WorkspaceViewModel::cancelImport()
{
    importWorker_.request_stop();
}
