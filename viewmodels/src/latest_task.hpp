#pragma once

#include <QMetaObject>
#include <QObject>
#include <QString>

#include <exception>
#include <functional>
#include <optional>
#include <thread>
#include <utility>

namespace ocdb {

// Each view keeps at most one worker and one queued replacement. Completion runs on the owner's thread.
class LatestTask {
public:
    using Completion = std::function<void()>;
    using Work = std::function<Completion(std::stop_token)>;
    using Failure = std::function<void(QString)>;

    explicit LatestTask(QObject& owner) : owner_(owner) {}

    void submit(Work work, Failure failure)
    {
        pending_ = Request{std::move(work), std::move(failure), ++ticket_};
        if (running_) worker_.request_stop();
        else launch();
    }

    void cancel()
    {
        ++ticket_;
        pending_.reset();
        worker_.request_stop();
    }

private:
    struct Request {
        Work work;
        Failure failure;
        quint64 ticket;
    };

    void launch()
    {
        running_ = pending_.has_value();
        if (!running_) return;
        auto request = std::move(*pending_);
        pending_.reset();
        try {
            worker_ = std::jthread([this, request](std::stop_token stop) {
                Completion complete;
                try {
                    complete = request.work(stop);
                } catch (const std::exception& error) {
                    complete = [failure = request.failure, message = QString::fromUtf8(error.what())] { failure(message); };
                }
                QMetaObject::invokeMethod(&owner_, [this, ticket = request.ticket, stop, complete = std::move(complete)] {
                    if (ticket == ticket_ && !stop.stop_requested()) complete();
                    launch();
                }, Qt::QueuedConnection);
            });
        } catch (const std::exception& error) {
            running_ = false;
            request.failure(QString::fromUtf8(error.what()));
        }
    }

    QObject& owner_;
    std::optional<Request> pending_;
    quint64 ticket_ = 0;
    bool running_ = false;
    std::jthread worker_;
};

}
