#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

class QLockFile;

namespace ocdb {

// The folder of one session. Homebase deletes it when it closes. After a crash, or when Windows ends the session,
// the folder stays and the next start finds it. A lock file tells whether its session is still running.
class SessionFolder {
public:
    SessionFolder(QString path, std::unique_ptr<QLockFile> lock, bool kept);
    ~SessionFolder(); // Deletes the folder unless it is kept.

    [[nodiscard]] const QString& path() const { return path_; }
    void setKept(bool kept) { kept_ = kept; }

private:
    QString path_;
    std::unique_ptr<QLockFile> lock_;
    bool kept_;
};

// What an earlier session left.
struct EarlierSession {
    struct Batch {
        std::filesystem::path path;
        quint64 games;
    };
    std::vector<std::shared_ptr<SessionFolder>> folders; // Its own first, then those it had restored.
    std::vector<Batch> clipbase;
    QByteArray board;
    QString boardTitle;
    QByteArray source;
    QString sourceFile;
};

// Holds the Clipbase of this session and, while it runs, a copy of the edits that are not saved yet.
// The copies are written on a worker in the order of the calls.
class SessionStore final : public QObject {
    Q_OBJECT

public:
    enum class Part { board, source };

    // Without a root the folder is temporary and nothing is restored from it.
    explicit SessionStore(const QString& root, QObject* parent = nullptr);
    ~SessionStore() override;

    [[nodiscard]] bool isValid() const { return folder_ != nullptr; }
    [[nodiscard]] QString filePath(const QString& name) const;

    void write(Part part, const QByteArray& bytes);
    void append(Part part, const QByteArray& bytes);
    void remove(Part part);
    void flush(); // Waits until everything is written.

    // Leaves the folder for the next start, or not.
    void setKept(bool kept);

    // Looks for earlier sessions on a worker. The newest is first. Empty ones are deleted.
    void findEarlier();
    // Makes the folders a part of this session. Its edits must have been passed to write() before.
    void adopt(const EarlierSession& session);
    void discard(EarlierSession session);

    // A new file in the folder for work that could not be put back where it was.
    [[nodiscard]] QString recoveredFile(const QString& name) const;

signals:
    void earlierFound(const std::vector<ocdb::EarlierSession>& sessions);

private:
    struct Worker;

    QString root_;
    std::shared_ptr<SessionFolder> folder_;
    std::vector<std::shared_ptr<SessionFolder>> adopted_;
    std::unique_ptr<Worker> worker_;
};

}
