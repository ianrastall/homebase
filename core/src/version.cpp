#include <chesscore/version.hpp>

#include "version_config.hpp"

std::string_view chesscore::version() noexcept
{
    return OCDB_PROJECT_VERSION;
}
