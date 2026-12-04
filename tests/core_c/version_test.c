#include <chesscore_c.h>

#include <stdio.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "Line %d: %s (%s)\n", __LINE__, #condition, ocdb_last_error()); \
        return 1; \
    } \
} while (0)

int main(void)
{
    uint32_t abi_version = 0;
    size_t required = 0;
    char version[64] = "";

    CHECK(ocdb_get_abi_version(NULL) == OCDB_INVALID_ARGUMENT);
    CHECK(ocdb_last_error()[0] != '\0');
    CHECK(ocdb_get_abi_version(&abi_version) == OCDB_OK);
    CHECK(abi_version >= 1 && ocdb_last_error()[0] == '\0');

    CHECK(ocdb_get_version(NULL, 0, &required) == OCDB_OK);
    CHECK(required > 1 && required <= sizeof(version));
    CHECK(ocdb_get_version(version, required - 1, &required) == OCDB_BUFFER_TOO_SMALL);
    CHECK(version[0] == '\0' && ocdb_last_error()[0] != '\0');
    CHECK(ocdb_get_version(version, required, &required) == OCDB_OK);
    CHECK(strlen(version) + 1 == required && ocdb_last_error()[0] == '\0');
    return 0;
}
