add_library(viewmodels STATIC src/workspace_view_model.cpp include/ocdb/workspace_view_model.hpp
    src/session_store.cpp include/ocdb/session_store.hpp
    src/opening_tree_view_model.cpp include/ocdb/opening_tree_view_model.hpp
    src/game_table_view_model.cpp src/game_table_model.cpp
    src/game_catalog_view_model.cpp include/ocdb/game_catalog_view_model.hpp
    src/game_preview_view_model.cpp include/ocdb/game_preview_view_model.hpp
    src/board_analysis_view_model.cpp include/ocdb/board_analysis_view_model.hpp
    src/tournament_view_model.cpp include/ocdb/tournament_view_model.hpp
    src/pgn_extract_view_model.cpp include/ocdb/pgn_extract_view_model.hpp
    src/pgn_source_view_model.cpp include/ocdb/pgn_source_view_model.hpp
    src/ratings_view_model.cpp include/ocdb/ratings_view_model.hpp
    src/crosstable_view_model.cpp include/ocdb/crosstable_view_model.hpp include/ocdb/listed_games.hpp
    src/book_view_model.cpp include/ocdb/book_view_model.hpp
    src/board_syzygy_view_model.cpp include/ocdb/board_syzygy_view_model.hpp)
target_include_directories(viewmodels PUBLIC include)
target_link_libraries(viewmodels PUBLIC Qt6::Core Qt6::Gui services PRIVATE chesscore)
set_target_properties(viewmodels PROPERTIES AUTOMOC ON)
titania_set_warnings(viewmodels)
