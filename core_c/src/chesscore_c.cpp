#include <chesscore_c.h>

#include <chesscore/version.hpp>

#include <cstring>

namespace {

constexpr uint32_t abi_version = 1;
thread_local const char* last_error = "";

ocdb_status fail(ocdb_status status, const char* message) noexcept
{
    last_error = message;
    return status;
}

}

ocdb_status OCDB_CALL ocdb_get_abi_version(uint32_t* version) noexcept
{
    last_error = "";
    if (!version) {
        return fail(OCDB_INVALID_ARGUMENT, "An ABI version output is required.");
    }
    *version = abi_version;
    return OCDB_OK;
}

ocdb_status OCDB_CALL ocdb_get_version(char* buffer, size_t capacity, size_t* required) noexcept
{
    last_error = "";
    if (!required || (!buffer && capacity != 0)) {
        return fail(OCDB_INVALID_ARGUMENT, "Provide a size output and a valid buffer or zero capacity.");
    }

    const auto version = chesscore::version();
    *required = version.size() + 1;
    if (!buffer) {
        return OCDB_OK;
    }
    if (capacity < *required) {
        return fail(OCDB_BUFFER_TOO_SMALL, "The version buffer is too small.");
    }

    std::memcpy(buffer, version.data(), version.size());
    buffer[version.size()] = '\0';
    return OCDB_OK;
}

const char* OCDB_CALL ocdb_last_error(void) noexcept
{
    return last_error;
}
