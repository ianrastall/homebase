#pragma once

#include <filesystem>

namespace chesscore::detail {

// Completes or undoes a compaction that a crash interrupted. Without one it costs a look for its folder.
void settle_compaction(const std::filesystem::path& directory);

}
