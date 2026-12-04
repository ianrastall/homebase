#include "theme.hpp"

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QStyleHints>
#include <QWidget>

void ocdb::ui::applyTheme(QApplication& app)
{
    app.setStyle(QStringLiteral("Fusion"));
    app.styleHints()->setColorScheme(Qt::ColorScheme::Dark);

    QPalette palette;
    palette.setColor(QPalette::Window, QColor(34, 37, 40));
    palette.setColor(QPalette::WindowText, QColor(230, 232, 233));
    palette.setColor(QPalette::Base, QColor(27, 30, 33));
    palette.setColor(QPalette::AlternateBase, QColor(33, 37, 40));
    palette.setColor(QPalette::Text, QColor(230, 232, 233));
    palette.setColor(QPalette::Button, QColor(45, 49, 53));
    palette.setColor(QPalette::ButtonText, QColor(230, 232, 233));
    palette.setColor(QPalette::Highlight, QColor(50, 101, 96));
    palette.setColor(QPalette::HighlightedText, QColor(255, 255, 255));
    palette.setColor(QPalette::Link, QColor(140, 203, 190));
    palette.setColor(QPalette::ToolTipBase, QColor(45, 49, 53));
    palette.setColor(QPalette::ToolTipText, QColor(230, 232, 233));
    palette.setColor(QPalette::PlaceholderText, QColor(162, 171, 177));
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        palette.setColor(QPalette::Disabled, role, QColor(130, 139, 146));
    }
    app.setPalette(palette);
}

void ocdb::ui::styleDockManager(QWidget& manager)
{
    manager.setStyleSheet(QStringLiteral(R"(
        ads--CDockAreaTitleBar { background: palette(window); }
        ads--CDockWidgetTab { background: palette(button); color: palette(button-text); }
        ads--CDockWidgetTab[activeTab="true"] { background: palette(base); }
    )"));
}
