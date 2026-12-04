#pragma once

#include <QObject>
#include <QString>

namespace ocdb {

class WorkspaceViewModel final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString version READ version CONSTANT)

public:
    enum class Window { Databases, Database, Board, EngineTournaments };
    Q_ENUM(Window)

    using QObject::QObject;

    [[nodiscard]] QString version() const;

public slots:
    void openWindow(Window window);

signals:
    void windowRequested(Window window);
};

}
