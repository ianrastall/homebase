#pragma once

#include <QObject>
#include <QString>

#include <thread>

namespace ocdb {

class WorkspaceViewModel final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool importing READ importing NOTIFY importingChanged)

public:
    enum class Window { Databases, Database, Board, EngineTournaments };
    Q_ENUM(Window)
    enum class PgnTextEncoding { utf8, latin1, mixed_utf8_windows1252 };
    Q_ENUM(PgnTextEncoding)

    using QObject::QObject;
    ~WorkspaceViewModel() override;

    [[nodiscard]] QString version() const;
    [[nodiscard]] bool importing() const noexcept { return importing_; }

public slots:
    void openWindow(Window window);
    void importPgn(const QString& source, const QString& destination, PgnTextEncoding encoding);
    void cancelImport();

signals:
    void windowRequested(Window window);
    void importingChanged(bool importing);
    void importFinished(bool ok, const QString& message);

private:
    bool importing_ = false;
    std::jthread importWorker_;
};

}
