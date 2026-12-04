#include <ocdb/workspace_view_model.hpp>

#include <chesscore/version.hpp>

QString ocdb::WorkspaceViewModel::version() const
{
    const auto version = chesscore::version();
    return QString::fromLatin1(version.data(), static_cast<qsizetype>(version.size()));
}

void ocdb::WorkspaceViewModel::openWindow(Window window)
{
    emit windowRequested(window);
}
