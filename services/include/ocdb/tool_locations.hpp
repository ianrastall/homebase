#pragma once

#include <QDir>

namespace ocdb::services {

[[nodiscard]] QDir bundledToolsDirectory();

// The chosen program when it still exists, otherwise the first name found in the tools folder or on PATH.
[[nodiscard]] QString findTool(const QString& chosen, const QStringList& names);

}
