# ADS 4.5.0 reads Git metadata from the embedding project. Use its own checkout.
set(module "${ADS_SOURCE_DIR}/cmake/modules/Versioning.cmake")
file(READ "${module}" original)
string(REPLACE "WORKING_DIRECTORY \${CMAKE_SOURCE_DIR}"
    "WORKING_DIRECTORY \${CMAKE_CURRENT_LIST_DIR}" patched "${original}")
string(REPLACE "COMMAND git rev-parse" "COMMAND git -C \"\${CMAKE_CURRENT_LIST_DIR}\" rev-parse"
    patched "${patched}")
if(NOT patched STREQUAL original)
    file(WRITE "${module}" "${patched}")
endif()
