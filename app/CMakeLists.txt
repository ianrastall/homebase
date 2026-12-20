titania_add_app(app
    OUTPUT_NAME OpenChessDb
    DISPLAY_NAME "Homebase"
    ICON resources/homebase.ico
    SOURCES main.cpp workspace.cpp windows.cpp book_pane.cpp catalog_pane.cpp game_preview_pane.cpp chessboard_widget.cpp
        opening_tree_pane.cpp board_annotations.cpp board_analysis_pane.cpp board_explorer.cpp board_syzygy_pane.cpp tournament_panes.cpp pgn_extract_pane.cpp ratings_pane.cpp
        crosstable_pane.cpp board_notation.cpp pgn_source_pane.cpp
)
target_link_libraries(app PRIVATE viewmodels services titania::ui_docking Qt6::Svg)
qt_add_resources(app merida PREFIX "/merida" BASE resources/merida FILES
    resources/merida/wP.svg resources/merida/wN.svg resources/merida/wB.svg resources/merida/wR.svg
    resources/merida/wQ.svg resources/merida/wK.svg resources/merida/bP.svg resources/merida/bN.svg
    resources/merida/bB.svg resources/merida/bR.svg resources/merida/bQ.svg resources/merida/bK.svg)

set(player_names_archive "${PROJECT_SOURCE_DIR}/data/player-names.tar.gz")
set(player_names_stage "${CMAKE_CURRENT_BINARY_DIR}/player-names")
set(player_names_bin "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/player-names.bin")
file(MAKE_DIRECTORY "${player_names_stage}")
add_custom_command(OUTPUT "${player_names_bin}"
    COMMAND "${CMAKE_COMMAND}" -E tar xf "${player_names_archive}"
    COMMAND "${CMAKE_COMMAND}" -E rm -f player-names.bin
    COMMAND "$<TARGET_FILE:cli>" pack-player-names player-names.tsv player-names.bin
    COMMAND "${CMAKE_COMMAND}" -E rename player-names.bin "${player_names_bin}"
    DEPENDS cli "${player_names_archive}"
    WORKING_DIRECTORY "${player_names_stage}"
    COMMENT "Packing the bundled player-name aliases"
    VERBATIM)
add_custom_target(app_player_names DEPENDS "${player_names_bin}")
add_dependencies(app app_player_names)
