#include "workspace.hpp"

#include <titania/application.hpp>

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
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
    identity.version = ocdb::WorkspaceViewModel::version();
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
    arguments.addPositionalArgument(QStringLiteral("database"), QStringLiteral("Homebase database folder or PGN file to open."),
        QStringLiteral("[database.ocdb|games.pgn]"));
    arguments.process(app);
    const auto files = arguments.positionalArguments();
    if (files.size() > 1) arguments.showHelp(2);

    const bool testing = arguments.isSet(smokeTest);
    ocdb::WorkspaceViewModel viewModel(nullptr, testing ? QString{}
        : QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("sessions")));
    ocdb::ui::Workspace workspace(viewModel);
    using Window = ocdb::WorkspaceViewModel::Window;
    viewModel.openWindow(Window::Databases);
    viewModel.session().findEarlier();
    if (!files.isEmpty()) {
        const QFileInfo file(files.front());
        if (file.suffix().compare(QStringLiteral("pgn"), Qt::CaseInsensitive) == 0) viewModel.openPgnSource(file.absoluteFilePath());
        else viewModel.openGameDatabase(file.absoluteFilePath());
    }
    if (arguments.isSet(allWindows)) {
        viewModel.openWindow(Window::Database);
        viewModel.openWindow(Window::Board);
        viewModel.openWindow(Window::EngineTournaments);
        viewModel.openWindow(Window::OpeningBooks);
        viewModel.openWindow(Window::PgnTools);
        viewModel.openWindow(Window::PgnSource);
    }
    if (testing) {
        QTimer::singleShot(0, &app, [&] { app.exit(workspace.smokeTest() ? 0 : 1); });
    }
    return app.exec();
}
