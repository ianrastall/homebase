#pragma once

#include <ocdb/workspace_view_model.hpp>

#include <array>
#include <memory>

class QMainWindow;
class QMenu;

namespace titania {
class SettingsWindow;
}

namespace ocdb { class PgnSourceViewModel; }

namespace ocdb::ui {

class Workspace final : public QObject {
public:
    explicit Workspace(WorkspaceViewModel& viewModel);
    ~Workspace() override;

    [[nodiscard]] bool smokeTest();

protected:
    bool eventFilter(QObject* target, QEvent* event) override;

private:
    using Window = WorkspaceViewModel::Window;

    void showWindow(Window kind);
    std::unique_ptr<QMainWindow> createWindow(Window kind);
    void addImportMenu(QMainWindow& window);
    void addFileCommands(QMenu& file);
    void showSettings();
    bool confirmDiscardBoardEdits();
    // The PGN Source window's model, or null before it opens.
    PgnSourceViewModel* sourceModel() const;

    WorkspaceViewModel& viewModel_;
    std::array<std::unique_ptr<QMainWindow>, 7> windows_;
    std::unique_ptr<titania::SettingsWindow> settings_;
};

}
