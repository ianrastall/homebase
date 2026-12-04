#include <ocdb/workspace_view_model.hpp>

#include <QCoreApplication>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    return Catch::Session().run(argc, argv);
}

TEST_CASE("Workspace forwards requests for each main window")
{
    ocdb::WorkspaceViewModel viewModel;
    using Window = ocdb::WorkspaceViewModel::Window;
    const std::vector expected{Window::Databases, Window::Database, Window::Board, Window::EngineTournaments};
    std::vector<Window> requests;
    QObject::connect(&viewModel, &ocdb::WorkspaceViewModel::windowRequested, &viewModel,
        [&requests](Window window) { requests.push_back(window); });

    for (const auto window : expected) {
        viewModel.openWindow(window);
    }

    REQUIRE(requests == expected);
    REQUIRE_FALSE(viewModel.version().isEmpty());
}
