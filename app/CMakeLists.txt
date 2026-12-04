include(FetchContent)
set(ADS_VERSION 4.5.0)
set(BUILD_STATIC OFF)
set(BUILD_EXAMPLES OFF)
set(QT_VERSION_MAJOR 6)
set(QT_DIR "${Qt6_DIR}")
FetchContent_Declare(qtads
    GIT_REPOSITORY https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System.git
    GIT_TAG 87cffe5d40307c61141c88b88c10c5e7d181d880
    PATCH_COMMAND "${CMAKE_COMMAND}" "-DADS_SOURCE_DIR=<SOURCE_DIR>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/FixAdsVersioning.cmake"
    EXCLUDE_FROM_ALL
    SYSTEM
)
# ADS skips its module-path setup when the source version is supplied explicitly.
set(qtads_source "${FETCHCONTENT_BASE_DIR}/qtads-src")
if(FETCHCONTENT_SOURCE_DIR_QTADS)
    set(qtads_source "${FETCHCONTENT_SOURCE_DIR_QTADS}")
endif()
list(PREPEND CMAKE_MODULE_PATH "${qtads_source}/cmake/modules")
FetchContent_MakeAvailable(qtads)

qt_add_executable(app WIN32
    main.cpp
    theme.cpp
    workspace.cpp
    windows.cpp
    book_pane.cpp
)
set_target_properties(app PROPERTIES OUTPUT_NAME OpenChessDb)
target_link_libraries(app PRIVATE
    viewmodels services
    Qt6::Widgets Qt6::Svg ads::qtadvanceddocking-qt6
)
target_include_directories(app SYSTEM PRIVATE "${qtads_SOURCE_DIR}/src")
ocdb_set_warnings(app)

if(WIN32)
    set_target_properties(qtadvanceddocking-qt6 PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    target_sources(app PRIVATE resources/homebase.rc)
    target_include_directories(app PRIVATE resources)
    target_link_libraries(app PRIVATE shell32)
    qt_add_resources(app homebase_icon PREFIX "/" FILES resources/homebase.ico)
endif()
