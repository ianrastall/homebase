#include <ocdb/pgn_extract_view_model.hpp>

#include <ocdb/tool_locations.hpp>

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QSettings>
#include <QStandardPaths>

namespace ocdb {
namespace {

const auto executableSetting = QStringLiteral("tools/pgnExtract");
const auto executableName = QStringLiteral("pgn-extract.exe");

QString games(quint64 count)
{
    return count == 1 ? PgnExtractViewModel::tr("1 game") : PgnExtractViewModel::tr("%1 games").arg(QLocale().toString(count));
}

}

PgnExtractViewModel::PgnExtractViewModel(QObject* parent, const QString& executable)
    : QObject(parent), executable_(executable)
{
    if (executable_.isEmpty()) executable_ = QSettings().value(executableSetting).toString();
    if (!QFileInfo(executable_).isFile()) executable_ = services::bundledToolsDirectory().filePath(executableName);
    if (!QFileInfo(executable_).isFile()) executable_ = QStandardPaths::findExecutable(executableName);
    status_ = executable_.isEmpty() ? tr("Choose pgn-extract.exe to start.") : tr("Add PGN files or databases.");
    connect(&process_, &services::PgnExtractProcess::progress, this, [this](const QString& phase, quint64 count) {
        status_ = count ? tr("%1 %2").arg(phase, games(count)) : phase;
        emit changed();
    });
    connect(&process_, &services::PgnExtractProcess::finished, this, &PgnExtractViewModel::finish);
}

void PgnExtractViewModel::setExecutable(const QString& path)
{
    if (running() || path.isEmpty() || path == executable_) return;
    executable_ = path;
    QSettings().setValue(executableSetting, path);
    emit changed();
}

void PgnExtractViewModel::addSources(const QStringList& paths)
{
    if (running()) return;
    const auto before = sources_.size();
    for (const auto& path : paths) {
        const auto absolute = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
        if (!path.isEmpty() && !sources_.contains(absolute, Qt::CaseInsensitive)) sources_.append(absolute);
    }
    if (sources_.size() != before) emit sourcesChanged();
}

void PgnExtractViewModel::removeSource(qsizetype index)
{
    if (running() || index < 0 || index >= sources_.size()) return;
    sources_.removeAt(index);
    emit sourcesChanged();
}

void PgnExtractViewModel::run(services::PgnExtractJob job)
{
    if (running()) return;
    job.executable = executable_;
    job.sources = sources_;
    filtered_ = job.filtered();
    cancelling_ = false;
    result_ = {};
    process_.start(job);
}

void PgnExtractViewModel::cancel()
{
    if (!running() || cancelling_) return;
    cancelling_ = true;
    process_.cancel();
    emit changed();
}

void PgnExtractViewModel::finish(const QString& error, const services::PgnExtractResult& result)
{
    cancelling_ = false;
    result_ = result;
    if (!error.isEmpty()) {
        status_ = error;
    } else {
        const auto name = [](const QString& path) { return QFileInfo(path).fileName(); };
        QStringList lines{result.files == 1
            ? tr("Read %1. Wrote %2 to %3.").arg(games(result.read), games(result.written), name(result.output))
            : tr("Read %1. Wrote %2 to %3 files in %4.").arg(games(result.read), games(result.written),
                QLocale().toString(result.files), name(result.output))};
        if (result.sameMoves)
            lines += tr("%1 with the same moves as an earlier game: %2.").arg(games(result.sameMoves), name(result.sameMovesFile));
        if (result.excluded())
            lines += filtered_ ? tr("%1 did not match or could not be read.").arg(games(result.excluded()))
                : tr("Left out as unreadable: %1.").arg(games(result.excluded()));
        if (!result.reportFile.isEmpty()) lines += tr("Problems found in the input: %1.").arg(name(result.reportFile));
        status_ = lines.join(u'\n');
    }
    emit changed();
}

}
