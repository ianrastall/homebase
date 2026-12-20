# A mapped file raises a Windows exception when its drive fails or goes away. With /EHa it unwinds like any other
# error, so a job ends with a message. The read mapping in database.cpp translates it.
if(MSVC)
    string(REPLACE "/EHsc" "/EHa" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

add_library(chesscore STATIC src/version.cpp src/db/database.cpp src/db/storage.cpp src/db/maintenance.cpp src/db/catalog_builder.cpp src/db/rating_builder.cpp src/db/crosstable_builder.cpp src/db/player_names.cpp src/pgn/pgn.cpp src/pgn/source_game.cpp src/pgn/source_tags.cpp src/pgn/pgn_source.cpp src/game/game.cpp
    src/game/game_columns.cpp src/game/game_editor.cpp src/game/uci.cpp src/game/syzygy.cpp src/book/polyglot.cpp)
add_library(fathom STATIC third_party/fathom/tbprobe.c)
set_source_files_properties(third_party/fathom/tbprobe.c PROPERTIES LANGUAGE CXX)
target_include_directories(fathom SYSTEM PUBLIC third_party/fathom)
target_compile_options(fathom PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus>)
set_target_properties(fathom PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(fathom PRIVATE TB_NO_THREADS)
target_link_libraries(chesscore PRIVATE fathom)
target_include_directories(chesscore PUBLIC include)
target_include_directories(chesscore PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(chesscore SYSTEM PRIVATE third_party)
target_compile_definitions(chesscore PRIVATE CHESS_NO_EXCEPTIONS)
set_target_properties(chesscore PROPERTIES POSITION_INDEPENDENT_CODE ON)
configure_file(src/version_config.hpp.in version_config.hpp @ONLY)
titania_set_warnings(chesscore)
set_target_properties(chesscore PROPERTIES COMPILE_WARNING_AS_ERROR ON)
