#pragma once

#include <ocdb/fastchess_process.hpp>

#include <memory>

class QAbstractItemModel;

namespace ocdb {

class WorkspaceViewModel;

class TournamentViewModel final : public QObject {
    Q_OBJECT
public:
    explicit TournamentViewModel(WorkspaceViewModel& workspace, QObject* parent = nullptr,
        const QString& executable = {}, const QString& outputRoot = {});
    ~TournamentViewModel() override;

    [[nodiscard]] QAbstractItemModel* results() const;
    [[nodiscard]] QAbstractItemModel* standings() const;
    [[nodiscard]] services::TournamentSetup setup() const;
    [[nodiscard]] const QString& status() const;
    [[nodiscard]] const QString& runDirectory() const;
    [[nodiscard]] bool running() const;
    [[nodiscard]] bool stopping() const;
    [[nodiscard]] int completed() const;
    [[nodiscard]] int total() const;
    [[nodiscard]] int imported() const;
    [[nodiscard]] const QString& importError() const;

    void start(services::TournamentSetup setup);
    void stop();

signals:
    void changed();
    void started();
    void logText(const QString& text);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}
