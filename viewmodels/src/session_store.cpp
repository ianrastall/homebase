#include <ocdb/session_store.hpp>

#include "session_data.hpp"

#include <chesscore/game_table.hpp>

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSaveFile>
#include <QTemporaryDir>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace ocdb {
namespace {

QString partName(SessionStore::Part part)
{
    return part == SessionStore::Part::board ? QStringLiteral("board.bin") : QStringLiteral("source.bin");
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

std::unique_ptr<QLockFile> lockFor(const QString& folder)
{
    auto lock = std::make_unique<QLockFile>(QDir(folder).filePath(QStringLiteral("lock")));
    lock->setStaleLockTime(0); // Only the end of its process makes a lock stale.
    return lock;
}

// Held while a folder gets its lock, so that another instance does not take the folder for an abandoned one.
std::unique_ptr<QLockFile> lockRoot(const QString& root)
{
    auto lock = std::make_unique<QLockFile>(QDir(root).filePath(QStringLiteral("sessions.lock")));
    return lock->tryLock(3000) ? std::move(lock) : nullptr;
}

std::shared_ptr<SessionFolder> createFolder(const QString& root)
{
    if (root.isEmpty()) {
        QTemporaryDir directory(QDir::temp().filePath(QStringLiteral("Homebase-Session-XXXXXX")));
        directory.setAutoRemove(false);
        return directory.isValid() ? std::make_shared<SessionFolder>(directory.path(), nullptr, false) : nullptr;
    }
    if (!QDir().mkpath(root)) return nullptr;
    const auto guard = lockRoot(root);
    QTemporaryDir directory(QDir(root).filePath(QStringLiteral("session-XXXXXX")));
    if (!directory.isValid()) return nullptr;
    auto lock = lockFor(directory.path());
    if (!lock->tryLock(0)) return nullptr;
    directory.setAutoRemove(false);
    return std::make_shared<SessionFolder>(directory.path(), std::move(lock), false);
}

int batchNumber(const QString& name)
{
    return name.mid(6, name.size() - 11).toInt(); // batch-N.ocdb
}

const auto adoptedName = QStringLiteral("restored.txt");

struct FoundFolder {
    EarlierSession session;
    QStringList adopted;
};

FoundFolder readFolder(const QString& path, std::unique_ptr<QLockFile> lock)
{
    FoundFolder found;
    auto& session = found.session;
    const QDir directory(path);
    auto names = directory.entryList({QStringLiteral("batch-*.ocdb")}, QDir::Dirs);
    std::ranges::sort(names, {}, batchNumber);
    for (const auto& name : names) {
        const auto batch = chesscore::open_game_source(directory.filePath(name).toStdWString());
        if (batch) session.clipbase.push_back({batch->path, batch->games});
    }
    session.board = readFile(directory.filePath(partName(SessionStore::Part::board)));
    if (const auto board = session_data::readBoard(session.board)) session.boardTitle = board->title;
    else session.board.clear();
    session.source = readFile(directory.filePath(partName(SessionStore::Part::source)));
    if (const auto source = session_data::readSource(session.source); source && !source->steps.empty()) session.sourceFile = source->path;
    else session.source.clear();
    session.folders.push_back(std::make_shared<SessionFolder>(path, std::move(lock), true));
    found.adopted = QString::fromUtf8(readFile(directory.filePath(adoptedName))).split(u'\n', Qt::SkipEmptyParts);
    return found;
}

// A session that had restored an earlier one uses the games in its folder.
void join(std::vector<FoundFolder>& found, std::size_t index)
{
    for (const auto& name : QStringList(std::exchange(found[index].adopted, {}))) {
        const auto other = std::ranges::find_if(found, [&](const FoundFolder& folder) {
            return !folder.session.folders.empty() && &folder != &found[index] && QFileInfo(folder.session.folders.front()->path()).fileName() == name;
        });
        if (other == found.end()) continue;
        join(found, static_cast<std::size_t>(other - found.begin()));
        auto& session = found[index].session;
        auto earlier = std::exchange(other->session, {});
        session.folders.append_range(earlier.folders);
        session.clipbase.insert(session.clipbase.begin(), earlier.clipbase.begin(), earlier.clipbase.end());
    }
}

}

SessionFolder::SessionFolder(QString path, std::unique_ptr<QLockFile> lock, bool kept)
    : path_(std::move(path)), lock_(std::move(lock)), kept_(kept) {}

SessionFolder::~SessionFolder()
{
    lock_.reset(); // Windows does not delete an open file.
    if (!kept_) QDir(path_).removeRecursively();
}

struct SessionStore::Worker {
    std::mutex mutex;
    std::condition_variable_any changed;
    std::deque<std::function<void()>> jobs;
    bool active = false;
    std::jthread thread;

    Worker()
    {
        thread = std::jthread([this](std::stop_token stop) {
            std::unique_lock lock(mutex);
            while (changed.wait(lock, stop, [this] { return !jobs.empty(); })) {
                const auto job = std::move(jobs.front());
                jobs.pop_front();
                active = true;
                lock.unlock();
                job();
                lock.lock();
                active = false;
                changed.notify_all();
            }
        });
    }

    void submit(std::function<void()> job)
    {
        {
            const std::lock_guard lock(mutex);
            jobs.push_back(std::move(job));
        }
        changed.notify_all();
    }

    void flush()
    {
        std::unique_lock lock(mutex);
        changed.wait(lock, [this] { return jobs.empty() && !active; });
    }
};

SessionStore::SessionStore(const QString& root, QObject* parent)
    : QObject(parent), root_(root), folder_(createFolder(root)), worker_(std::make_unique<Worker>())
{
    if (!folder_) qWarning() << "Could not create the session folder in" << (root.isEmpty() ? QDir::tempPath() : root);
}

SessionStore::~SessionStore()
{
    worker_->flush();
    worker_.reset();
}

QString SessionStore::filePath(const QString& name) const { return QDir(folder_->path()).filePath(name); }

void SessionStore::write(Part part, const QByteArray& bytes)
{
    if (!folder_) return;
    worker_->submit([path = filePath(partName(part)), bytes] {
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            qWarning() << "Could not keep a copy of unsaved changes:" << file.errorString();
    });
}

void SessionStore::append(Part part, const QByteArray& bytes)
{
    if (!folder_) return;
    worker_->submit([path = filePath(partName(part)), bytes] {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Append) || file.write(bytes) != bytes.size() || !file.flush())
            qWarning() << "Could not keep a copy of unsaved changes:" << file.errorString();
    });
}

void SessionStore::remove(Part part)
{
    if (!folder_) return;
    worker_->submit([path = filePath(partName(part))] { QFile::remove(path); });
}

void SessionStore::flush() { worker_->flush(); }

void SessionStore::setKept(bool kept)
{
    if (root_.isEmpty()) return; // Nothing would find the folder.
    if (folder_) folder_->setKept(kept);
    for (const auto& folder : adopted_) folder->setKept(kept);
}

void SessionStore::findEarlier()
{
    if (root_.isEmpty()) return;
    worker_->submit([this, own = folder_ ? folder_->path() : QString{}] {
        std::vector<FoundFolder> found;
        if (const auto guard = lockRoot(root_)) {
            const auto folders = QDir(root_).entryInfoList({QStringLiteral("session-*")}, QDir::Dirs | QDir::NoSymLinks, QDir::Time);
            for (const auto& entry : folders) {
                const auto path = entry.absoluteFilePath();
                if (QFileInfo(own) == entry) continue;
                auto lock = lockFor(path);
                if (lock->tryLock(0)) found.push_back(readFolder(path, std::move(lock)));
            }
        }
        for (std::size_t i = 0; i < found.size(); ++i) join(found, i);
        std::vector<EarlierSession> sessions;
        for (auto& [session, adopted] : found) {
            if (session.folders.empty()) continue;
            if (session.clipbase.empty() && session.board.isEmpty() && session.source.isEmpty())
                for (const auto& folder : session.folders) folder->setKept(false);
            else sessions.push_back(std::move(session));
        }
        found.clear();
        if (sessions.empty()) return;
        QMetaObject::invokeMethod(this, [this, sessions = std::move(sessions)] { emit earlierFound(sessions); }, Qt::QueuedConnection);
    });
}

void SessionStore::adopt(const EarlierSession& session)
{
    if (!folder_) return;
    for (const auto& folder : session.folders) {
        folder->setKept(false);
        adopted_.push_back(folder);
    }
    worker_->submit([folders = session.folders, list = filePath(adoptedName)] {
        QFile file(list);
        if (file.open(QIODevice::WriteOnly | QIODevice::Append))
            for (const auto& folder : folders) file.write(QFileInfo(folder->path()).fileName().toUtf8() + '\n');
        for (const auto part : {Part::board, Part::source}) QFile::remove(QDir(folders.front()->path()).filePath(partName(part)));
    });
}

void SessionStore::discard(EarlierSession session)
{
    for (const auto& folder : session.folders) folder->setKept(false);
    // The last reference deletes the folder, which can be large.
    worker_->submit([folders = std::make_shared<std::vector<std::shared_ptr<SessionFolder>>>(std::move(session.folders))] { folders->clear(); });
}

QString SessionStore::recoveredFile(const QString& name) const
{
    const QDir directory(root_.isEmpty() ? QDir::tempPath() : QFileInfo(root_).absoluteDir().filePath(QStringLiteral("recovered")));
    return directory.filePath(QStringLiteral("%1 %2.pgn").arg(QFileInfo(name).completeBaseName(),
        QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH.mm.ss.zzz"))));
}

}
