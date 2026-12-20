#include "workspace.hpp"

#include <titania/application.hpp>

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QTimer>

int main(int argc, char* argv[])
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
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
    arguments.addPositionalArgument(QStringLiteral("database"), QStringLiteral("Homebase database folder to open."),
        QStringLiteral("[database.ocdb]"));
    arguments.process(app);
    const auto files = arguments.positionalArguments();
    if (files.size() > 1) arguments.showHelp(2);

    ocdb::ui::Workspace workspace(viewModel);
    using Window = ocdb::WorkspaceViewModel::Window;
    viewModel.openWindow(Window::Databases);
    if (!files.isEmpty()) viewModel.openGameDatabase(QFileInfo(files.front()).absoluteFilePath());
    if (arguments.isSet(allWindows)) {
        viewModel.openWindow(Window::Database);
        viewModel.openWindow(Window::Board);
        viewModel.openWindow(Window::EngineTournaments);
        viewModel.openWindow(Window::OpeningBooks);
        viewModel.openWindow(Window::PgnTools);
    }
    if (arguments.isSet(smokeTest)) {
        QTimer::singleShot(0, &app, [&] { app.exit(workspace.smokeTest() ? 0 : 1); });
    }
    return app.exec();
}
