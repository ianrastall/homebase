#include "workspace.hpp"

#include <titania/application.hpp>

#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>

int main(int argc, char* argv[])
{
    titania::AppIdentity identity{
        QStringLiteral("Homebase"),
        QStringLiteral("Homebase.OpenChessDb"), // Shared with every installed Start shortcut; never change.
        {},
        QStringLiteral("GPL-3.0-only"),
    };
    titania::prepareProcess(identity);
    QApplication app(argc, argv);
    ocdb::WorkspaceViewModel viewModel;
    identity.version = viewModel.version();
    titania::initialize(app, identity);
    // Versions before 0.4.0 stored settings under Homebase/Homebase.
    titania::importLegacySettings(QStringLiteral("Homebase"), QStringLiteral("Homebase"));

    QCommandLineParser arguments;
    arguments.addHelpOption();
    arguments.addVersionOption();
    QCommandLineOption allWindows(QStringLiteral("show-all-windows"), QStringLiteral("Open all workspace windows."));
    arguments.addOption(allWindows);
    QCommandLineOption smokeTest(QStringLiteral("smoke-test"));
    smokeTest.setFlags(QCommandLineOption::HiddenFromHelp);
    arguments.addOption(smokeTest);
    arguments.process(app);

    ocdb::ui::Workspace workspace(viewModel);
    using Window = ocdb::WorkspaceViewModel::Window;
    viewModel.openWindow(Window::Databases);
    if (arguments.isSet(allWindows)) {
        viewModel.openWindow(Window::Database);
        viewModel.openWindow(Window::Board);
        viewModel.openWindow(Window::EngineTournaments);
        viewModel.openWindow(Window::OpeningBooks);
    }
    if (arguments.isSet(smokeTest)) {
        QTimer::singleShot(0, &app, [&] { app.exit(workspace.smokeTest() ? 0 : 1); });
    }
    return app.exec();
}
