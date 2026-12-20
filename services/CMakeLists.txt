add_library(services STATIC src/tool_locations.cpp src/polyglot_process.cpp include/ocdb/polyglot_process.hpp
    src/stockfish_process.cpp include/ocdb/stockfish_process.hpp
    src/fastchess_process.cpp include/ocdb/fastchess_process.hpp
    src/pgn_extract_process.cpp include/ocdb/pgn_extract_process.hpp
    src/ordo_process.cpp include/ocdb/ordo_process.hpp
    src/syzygy_files.cpp include/ocdb/syzygy_files.hpp)
target_include_directories(services PUBLIC include)
target_link_libraries(services PUBLIC Qt6::Core PRIVATE chesscore Qt6::Network)
qt_add_resources(services syzygy_catalog PREFIX "/syzygy" BASE resources FILES resources/syzygy.tsv)
titania_set_warnings(services)
set_target_properties(services PROPERTIES AUTOMOC ON)
