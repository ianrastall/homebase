add_executable(cli main.cpp)
set_target_properties(cli PROPERTIES OUTPUT_NAME ocdb-cli)
target_link_libraries(cli PRIVATE chesscore)
ocdb_set_warnings(cli)
