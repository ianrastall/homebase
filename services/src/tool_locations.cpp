#include <ocdb/tool_locations.hpp>

#include <QCoreApplication>

QDir ocdb::services::bundledToolsDirectory()
{
    return QDir(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tools")));
}
