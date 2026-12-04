#pragma once

#include <ocdb/workspace_view_model.hpp>

#include <array>
#include <memory>

class QMainWindow;

namespace ocdb::ui {

class Workspace final : public QObject {
public:
    explicit Workspace(WorkspaceViewModel& viewModel);
    ~Workspace() override;

    [[nodiscard]] bool smokeTest();

private:
    using Window = WorkspaceViewModel::Window;

    void showWindow(Window kind);
    std::unique_ptr<QMainWindow> createWindow(Window kind);
    void addImportMenu(QMainWindow& window);

    WorkspaceViewModel& viewModel_;
    std::array<std::unique_ptr<QMainWindow>, 5> windows_;
};

}
