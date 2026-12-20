#include <ocdb/ordo_process.hpp>

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QThread>

#include <algorithm>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ocdb::services {

OrdoProcess::OrdoProcess(QObject* parent) : QObject(parent)
{
    process_.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags |= CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS;
    });
    process_.setProcessChannelMode(QProcess::MergedChannels);
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) emit finished(tr("Could not start Ordo: %1").arg(process_.errorString()), {});
    });
    connect(&process_, &QProcess::readyRead, this, [this] {
        const auto text = process_.readAll();
        output_ = (output_ + text).right(4000);
        if (job_.simulations > 0 && text.contains('*')) emit progress(static_cast<int>(std::min<qsizetype>(100, output_.count('*') * 2)));
    });
    connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (status == QProcess::NormalExit && code == 0) {
            readResult();
            return;
        }
        const auto detail = QString::fromLocal8Bit(output_ + process_.readAll()).trimmed().right(2000);
        emit finished(tr("Ordo could not calculate the ratings.\n%1").arg(detail).trimmed(), {});
    });
}

OrdoProcess::~OrdoProcess() { stop(); }

void OrdoProcess::start(const OrdoJob& job)
{
    if (running()) return;
    job_ = job;
    output_.clear();
    for (const auto* name : {"ratings.csv", "ratings.txt"}) QFile::remove(QDir(job.folder).filePath(QLatin1StringView(name)));
    // Short options work in Ordo 1.0 and later. The games already connect every player, and -G skips Ordo's own check
    // for that, because the one in 1.0 wrongly refuses some large sets.
    QStringList arguments{job.simulations > 0 ? QStringLiteral("-Q") : QStringLiteral("-q"), QStringLiteral("-G"), QStringLiteral("-W"), QStringLiteral("-D"), QStringLiteral("-N"), QStringLiteral("1"),
        QStringLiteral("-a"), QString::number(job.average, 'f', 1), QStringLiteral("-p"), QStringLiteral("games.pgn"),
        QStringLiteral("-c"), QStringLiteral("ratings.csv"), QStringLiteral("-o"), QStringLiteral("ratings.txt")};
    if (job.anchor >= 0) arguments << QStringLiteral("-A") << QString::number(job.anchor);
    if (job.simulations > 0)
        arguments << QStringLiteral("-s") << QString::number(job.simulations)
                  << QStringLiteral("-n") << QString::number(std::max(1, QThread::idealThreadCount() / 2));
    process_.setWorkingDirectory(job.folder);
    process_.start(job.executable, arguments);
}

void OrdoProcess::stop()
{
    const QSignalBlocker quiet(process_);
    if (!running()) return;
    process_.kill();
    process_.waitForFinished(2000);
}

void OrdoProcess::readResult()
{
    const QDir folder(job_.folder);
    QFile table(folder.filePath(QStringLiteral("ratings.csv"))), text(folder.filePath(QStringLiteral("ratings.txt")));
    if (!table.open(QIODevice::ReadOnly) || !text.open(QIODevice::ReadOnly)) {
        emit finished(tr("Ordo did not write any ratings."), {});
        return;
    }
    OrdoResult result;
    table.readLine();
    while (!table.atEnd()) {
        // Rank, quoted player, rating, error margin or "-", points, games, percentage.
        const auto line = table.readLine().trimmed();
        if (line.isEmpty()) continue;
        const auto cells = line.split(',');
        bool playerOk = false, ratingOk = false, errorOk = false;
        OrdoRating row;
        if (cells.size() >= 4) {
            row.player = cells[1].mid(1, cells[1].size() - 2).toInt(&playerOk);
            row.rating = cells[2].toDouble(&ratingOk);
            const auto error = cells[3].toDouble(&errorOk);
            if (errorOk) row.error = error;
        }
        if (!playerOk || !ratingOk) {
            emit finished(tr("Homebase could not read the ratings from this version of Ordo."), {});
            return;
        }
        result.ratings.append(row);
    }
    const auto summary = QString::fromLatin1(text.readAll());
    const auto value = [&](const char* label) {
        const QRegularExpression pattern(QLatin1StringView(label) + QStringLiteral("\\s*=\\s*([^\\r\\n]+)"));
        return pattern.match(summary).captured(1).trimmed().replace(QStringLiteral("+/-"), QStringLiteral("±"));
    };
    result.whiteAdvantage = value("White advantage");
    result.drawRate = value("Draw rate \\(equal opponents\\)");
    emit finished({}, result);
}

}
