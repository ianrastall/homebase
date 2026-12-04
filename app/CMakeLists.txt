titania_add_app(app
    OUTPUT_NAME OpenChessDb
    DISPLAY_NAME "Homebase"
    ICON resources/homebase.ico
    SOURCES main.cpp workspace.cpp windows.cpp book_pane.cpp
)
target_link_libraries(app PRIVATE viewmodels services titania::ui_docking Qt6::Svg)
