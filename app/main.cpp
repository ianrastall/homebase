#include "theme.hpp"
#include "workspace.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <QTimer>

#ifdef Q_OS_WIN
#include <shobjidl.h>
#endif

int main(int argc, char* argv[])
{
#ifdef Q_OS_WIN
    SetCurrentProcessExplicitAppUserModelID(L"Homebase.OpenChessDb");
#endif
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Homebase"));
    app.setOrganizationName(QStringLiteral("Homebase"));
#ifdef Q_OS_WIN
    app.setWindowIcon(QIcon(QStringLiteral(":/resources/homebase.ico")));
#endif
    ocdb::WorkspaceViewModel viewModel;
    app.setApplicationVersion(viewModel.version());
    ocdb::ui::applyTheme(app);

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
