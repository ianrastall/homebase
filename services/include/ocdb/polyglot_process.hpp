#pragma once

#include <QProcess>
#include <QTimer>

#include <ocdb/staging_folder.hpp>

#include <memory>
#include <thread>

namespace ocdb::services {

class PolyglotProcess final : public QObject {
    Q_OBJECT

public:
    explicit PolyglotProcess(QObject* parent = nullptr);
    ~PolyglotProcess() override;

    void build(const QString& executable, const QString& pgn, const QString& output, int plies);
    void cancel();

signals:
    void busyChanged(bool busy);
    void outputReady(const QString& text);
    void finished(bool ok, const QString& message, const QString& path);

private:
    void launch(const QString& executable, const QString& pgn, int plies);
    void complete(bool ok, const QString& message);

    QProcess process_;
    QTimer timeout_;
    std::unique_ptr<StagingFolder> staging_;
    QString destination_;
    QString stopped_;
    std::jthread stagingWorker_;
};

}
