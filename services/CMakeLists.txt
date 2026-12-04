add_library(services STATIC src/tool_locations.cpp)
target_include_directories(services PUBLIC include)
target_link_libraries(services PUBLIC Qt6::Core PRIVATE chesscore)
ocdb_set_warnings(services)
