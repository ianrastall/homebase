#pragma once

#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QTemporaryDir>

#include <memory>

namespace ocdb::services {

// A folder beside the output of a job, deleted with the object. A lock in it tells whether its job still runs, so
// creating one also deletes those that a crash left in the same place.
class StagingFolder {
public:
    StagingFolder(const QString& output, const QString& prefix)
        : directory_(QFileInfo(output).absoluteDir().filePath(prefix + QStringLiteral("XXXXXX")))
    {
        if (!directory_.isValid()) return;
        lock_ = lockIn(directory_.path());
        (void)lock_->tryLock(0);
        const auto leftovers = QFileInfo(output).absoluteDir().entryInfoList({prefix + u'*'}, QDir::Dirs | QDir::Hidden | QDir::NoSymLinks);
        for (const auto& folder : leftovers) {
            if (folder.fileName().size() != prefix.size() + 6 || folder == QFileInfo(directory_.path())) continue;
            auto lock = lockIn(folder.absoluteFilePath());
            if (!lock->tryLock(0)) continue;
            lock.reset();
            QDir(folder.absoluteFilePath()).removeRecursively();
        }
    }
    ~StagingFolder() { lock_.reset(); } // Windows does not delete an open file.

    [[nodiscard]] bool isValid() const { return directory_.isValid(); }
    [[nodiscard]] QString path() const { return directory_.path(); }
    [[nodiscard]] QString filePath(const QString& name) const { return directory_.filePath(name); }

private:
    static std::unique_ptr<QLockFile> lockIn(const QString& folder)
    {
        auto lock = std::make_unique<QLockFile>(QDir(folder).filePath(QStringLiteral("lock")));
        lock->setStaleLockTime(0); // Only the end of its process makes it stale.
        return lock;
    }

    QTemporaryDir directory_;
    std::unique_ptr<QLockFile> lock_;
};

}
