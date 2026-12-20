add_executable(chesscore_tests core/version_test.cpp core/database_test.cpp core/browser_test.cpp core/polyglot_test.cpp core/uci_test.cpp core/syzygy_test.cpp core/pgn_source_test.cpp core/maintenance_test.cpp)
target_link_libraries(chesscore_tests PRIVATE chesscore Catch2::Catch2WithMain)
titania_set_warnings(chesscore_tests)
add_test(NAME core.database_and_version COMMAND chesscore_tests)

add_executable(chesscore_c_tests core_c/version_test.c)
target_link_libraries(chesscore_c_tests PRIVATE chesscore_c)
titania_set_warnings(chesscore_c_tests)
add_test(NAME c_abi.version COMMAND chesscore_c_tests)

add_test(NAME cli.version COMMAND cli --version)
set_tests_properties(cli.version PROPERTIES PASS_REGULAR_EXPRESSION "ocdb-cli ${PROJECT_VERSION}")

if(TITANIA_BUILD_GUI)
    add_executable(viewmodel_tests viewmodels/workspace_test.cpp viewmodels/stockfish_test.cpp viewmodels/tournament_test.cpp viewmodels/syzygy_test.cpp viewmodels/pgn_extract_test.cpp viewmodels/ratings_test.cpp viewmodels/crosstable_test.cpp viewmodels/pgn_source_test.cpp viewmodels/session_test.cpp)
    add_dependencies(viewmodel_tests app_player_names)
    target_link_libraries(viewmodel_tests PRIVATE viewmodels services chesscore Catch2::Catch2)
    titania_set_warnings(viewmodel_tests)
    add_test(NAME viewmodels.navigation COMMAND viewmodel_tests)
    titania_qt_test_environment(viewmodels.navigation)

    add_test(NAME app.workspace COMMAND app --smoke-test)
    set_tests_properties(app.workspace PROPERTIES TIMEOUT 30)
    titania_qt_test_environment(app.workspace)

    titania_add_style_check("${PROJECT_SOURCE_DIR}/app" "${PROJECT_SOURCE_DIR}/viewmodels")
endif()
