#ifndef CHESSCORE_C_H
#define CHESSCORE_C_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#if defined(OCDB_C_BUILD)
#define OCDB_API __declspec(dllexport)
#else
#define OCDB_API __declspec(dllimport)
#endif
#define OCDB_CALL __cdecl
#else
#define OCDB_API __attribute__((visibility("default")))
#define OCDB_CALL
#endif

#ifdef __cplusplus
#define OCDB_NOEXCEPT noexcept
extern "C" {
#else
#define OCDB_NOEXCEPT
#endif

typedef int32_t ocdb_status;
enum {
    OCDB_OK = 0,
    OCDB_INVALID_ARGUMENT = 1,
    OCDB_BUFFER_TOO_SMALL = 2
};

OCDB_API ocdb_status OCDB_CALL ocdb_get_abi_version(uint32_t* version) OCDB_NOEXCEPT;

/* required receives the byte count including the NUL. Pass NULL and zero to query it. */
OCDB_API ocdb_status OCDB_CALL ocdb_get_version(char* buffer, size_t capacity, size_t* required) OCDB_NOEXCEPT;

/* UTF-8 error from the most recent status call on this thread. */
OCDB_API const char* OCDB_CALL ocdb_last_error(void) OCDB_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif
