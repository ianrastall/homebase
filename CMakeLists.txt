cmake_minimum_required(VERSION 3.28)
project(OpenChessDb VERSION 0.13.0 LANGUAGES C CXX)

# titania-ui at a pinned tag from GitHub. Set FETCHCONTENT_SOURCE_DIR_TITANIA_UI in a
# user preset to build against a working copy instead. SOURCE_SUBDIR only populates it here, so the
# build conventions load before the library is added.
include(FetchContent)
set(TITANIA_UI_REPOSITORY "https://github.com/ianrastall/titania-ui.git" CACHE STRING "titania-ui Git repository")
FetchContent_Declare(titania_ui
    GIT_REPOSITORY "${TITANIA_UI_REPOSITORY}"
    GIT_TAG v0.4.0
    SOURCE_SUBDIR cmake
)
FetchContent_MakeAvailable(titania_ui)
include("${titania_ui_SOURCE_DIR}/cmake/TitaniaBuild.cmake")
titania_configure_project(QT_COMPONENTS Svg Network)
include(CTest)

add_subdirectory(core)
add_subdirectory(core_c)
add_subdirectory(cli)

if(TITANIA_BUILD_GUI)
    set(TITANIA_UI_DOCKING ON)
    add_subdirectory("${titania_ui_SOURCE_DIR}" "${titania_ui_BINARY_DIR}")
    add_subdirectory(services)
    add_subdirectory(viewmodels)
    add_subdirectory(app)
endif()

if(BUILD_TESTING)
    find_package(Catch2 3 CONFIG REQUIRED)
    add_subdirectory(tests)
endif()
