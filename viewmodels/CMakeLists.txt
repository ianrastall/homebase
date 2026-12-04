add_library(viewmodels STATIC src/workspace_view_model.cpp include/ocdb/workspace_view_model.hpp
    src/game_table_view_model.cpp src/game_table_model.cpp
    src/book_view_model.cpp include/ocdb/book_view_model.hpp)
target_include_directories(viewmodels PUBLIC include)
target_link_libraries(viewmodels PUBLIC Qt6::Core Qt6::Gui PRIVATE chesscore)
set_target_properties(viewmodels PROPERTIES AUTOMOC ON)
titania_set_warnings(viewmodels)
