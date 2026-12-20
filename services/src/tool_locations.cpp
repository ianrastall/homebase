#include <ocdb/tool_locations.hpp>

#include <QCoreApplication>
#include <QFileInfo>
#include <QStandardPaths>

QDir ocdb::services::bundledToolsDirectory()
{
    return QDir(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tools")));
}

QString ocdb::services::findTool(const QString& chosen, const QStringList& names)
{
    if (QFileInfo(chosen).isFile()) return chosen;
    const auto tools = bundledToolsDirectory();
    for (const auto& name : names) {
        if (QFileInfo(tools.filePath(name)).isFile()) return tools.filePath(name);
        if (const auto found = QStandardPaths::findExecutable(name); !found.isEmpty()) return found;
    }
    return {};
}
