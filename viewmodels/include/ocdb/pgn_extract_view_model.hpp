#pragma once

#include <ocdb/pgn_extract_process.hpp>

namespace ocdb {

class PgnExtractViewModel final : public QObject {
    Q_OBJECT

public:
    explicit PgnExtractViewModel(QObject* parent = nullptr, const QString& executable = {});

    [[nodiscard]] QString executable() const { return executable_; }
    void setExecutable(const QString& path);
    [[nodiscard]] QStringList sources() const { return sources_; }
    void addSources(const QStringList& paths);
    void removeSource(qsizetype index);

    [[nodiscard]] bool running() const { return process_.running(); }
    [[nodiscard]] bool cancelling() const { return cancelling_; }
    [[nodiscard]] QString status() const { return status_; }
    [[nodiscard]] const services::PgnExtractResult& result() const { return result_; }

    // The view model supplies the executable and the sources.
    void run(services::PgnExtractJob job);
    void cancel();

signals:
    void sourcesChanged();
    void changed();

private:
    void finish(const QString& error, const services::PgnExtractResult& result);

    services::PgnExtractProcess process_;
    services::PgnExtractResult result_;
    QString executable_;
    QStringList sources_;
    QString status_;
    bool filtered_ = false;
    bool cancelling_ = false;
};

}
