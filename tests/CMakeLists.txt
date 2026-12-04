add_executable(chesscore_tests core/version_test.cpp core/database_test.cpp core/polyglot_test.cpp)
target_link_libraries(chesscore_tests PRIVATE chesscore Catch2::Catch2WithMain)
ocdb_set_warnings(chesscore_tests)
add_test(NAME core.database_and_version COMMAND chesscore_tests)

add_executable(chesscore_c_tests core_c/version_test.c)
target_link_libraries(chesscore_c_tests PRIVATE chesscore_c)
ocdb_set_warnings(chesscore_c_tests)
add_test(NAME c_abi.version COMMAND chesscore_c_tests)
if(WIN32)
    set_property(TEST c_abi.version PROPERTY ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:$<TARGET_FILE_DIR:chesscore_c>")
endif()

add_test(NAME cli.version COMMAND cli --version)
set_tests_properties(cli.version PROPERTIES PASS_REGULAR_EXPRESSION "ocdb-cli ${PROJECT_VERSION}")

if(OCDB_BUILD_GUI)
    add_executable(viewmodel_tests viewmodels/workspace_test.cpp)
    target_link_libraries(viewmodel_tests PRIVATE viewmodels services Catch2::Catch2)
    ocdb_set_warnings(viewmodel_tests)
    add_test(NAME viewmodels.navigation COMMAND viewmodel_tests)

    add_test(NAME app.workspace COMMAND app --smoke-test)
    set_tests_properties(app.workspace PROPERTIES
        TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins"
    )
    if(WIN32)
        set_property(TEST viewmodels.navigation app.workspace PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endif()
endif()
