#include <ocdb/board_syzygy_view_model.hpp>

#include <ocdb/game_preview_view_model.hpp>
#include <chesscore/syzygy.hpp>

#include "latest_task.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <utility>

namespace ocdb {
namespace {

QString defaultDirectory()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("syzygy"));
}

bool reachable(QStringView pieces, QStringView target)
{
    int pawns = static_cast<int>(target.count(u'P'));
    for (const auto type : {u'Q', u'R', u'B', u'N'})
        pawns += static_cast<int>(std::max<qsizetype>(0, target.count(type) - pieces.count(type)));
    return pawns <= pieces.count(u'P');
}

std::filesystem::path nativePath(const QString& path)
{
    return std::filesystem::path(path.toStdU16String());
}

QString resultText(chesscore::TablebaseResult result)
{
    using Result = chesscore::TablebaseResult;
    using Model = BoardSyzygyViewModel;
    switch (result) {
    case Result::win: return Model::tr("Win");
    case Result::draw: return Model::tr("Draw");
    case Result::loss: return Model::tr("Loss");
    case Result::cursed_win: return Model::tr("Draw · win without the fifty-move rule");
    case Result::blessed_loss: return Model::tr("Draw · loss without the fifty-move rule");
    default: return Model::tr("Unavailable");
    }
}

}

BoardSyzygyViewModel::BoardSyzygyViewModel(GamePreviewViewModel& board, QObject* parent)
    : QObject(parent), board_(board), directory_(QSettings().value(QStringLiteral("syzygy/directory"), defaultDirectory()).toString()),
      filesTask_(std::make_unique<LatestTask>(*this)), probeTask_(std::make_unique<LatestTask>(*this))
{
    connect(&board_, &GamePreviewViewModel::gameChanged, this, [this] { refreshPosition(); });
    connect(&board_, &GamePreviewViewModel::positionChanged, this, [this] { refreshPosition(); });
    connect(&downloader_, &services::SyzygyDownload::progress, this, [this](const QString& file, qint64 bytes, qint64 total) {
        if (transferStatus_.isEmpty()) fileStatus_ = tr("Downloading %1…").arg(file);
        received_ = bytes;
        total_ = total;
        emit transferUpdated();
    });
    connect(&downloader_, &services::SyzygyDownload::finished, this, [this](const QString& error, bool cancelled) {
        downloading_ = false;
        transferStatus_ = cancelled ? tr("Download cancelled. Verified files were kept.") :
            error.isEmpty() ? tr("Download completed.") : error;
        scan();
    });
    refreshPosition();
}

BoardSyzygyViewModel::~BoardSyzygyViewModel() = default;

QStringList BoardSyzygyViewModel::positionFiles() const
{
    const auto* position = board_.position();
    if (!position) return {};
    QString white, black;
    for (const char piece : position->pieces) {
        if (piece >= 'A' && piece <= 'Z') white += QLatin1Char(piece);
        if (piece >= 'a' && piece <= 'z') black += QLatin1Char(static_cast<char>(piece - 'a' + 'A'));
    }
    if (white.size() + black.size() > 7) return {};
    QStringList names;
    for (const auto& file : services::syzygyCatalog()) {
        if (file.pieces() > white.size() + black.size()) continue;
        const QStringView material = QStringView(file.name).chopped(5);
        const auto divider = material.indexOf(u'v');
        const auto first = material.first(divider);
        const auto second = material.sliced(divider + 1);
        if ((reachable(white, first) && reachable(black, second)) || (reachable(black, first) && reachable(white, second)))
            names.append(file.name);
    }
    return names;
}

void BoardSyzygyViewModel::setActive(bool active)
{
    if (active_ == active) return;
    active_ = active;
    if (!active_) { probeTask_->cancel(); return; }
    if (localFiles_.isEmpty() && !busy()) scan();
    else refreshPosition(true);
}

bool BoardSyzygyViewModel::canUseMoves() const { return board_.editorReady() && !board_.saving(); }

void BoardSyzygyViewModel::playMove(int row)
{
    if (!canUseMoves() || row < 0 || row >= moves_.size() ||
        !board_.position() || board_.position()->fen != fen_) return;
    const auto& move = moves_[row];
    board_.playMove(move.from, move.to, move.promotion);
}

void BoardSyzygyViewModel::refreshPosition(bool force)
{
    const auto* position = board_.position();
    const auto fen = position ? position->fen : QByteArray{};
    if (!force && fen == fen_ && chess960_ == board_.chess960()) return;
    fen_ = fen;
    chess960_ = board_.chess960();
    probeTask_->cancel();
    if (!active_) return;
    moves_.clear();
    if (fen_.isEmpty()) status_ = tr("Open a game to check its tablebase moves.");
    else if (position->pieces.size() - position->pieces.count('.') > 7 || fen_.split(' ').value(2) != "-")
        status_ = tr("Syzygy covers positions with up to seven pieces and no castling rights.");
    else if (scanning_) status_ = tr("Reading tablebase files…");
    else {
        status_ = tr("Checking tablebase…");
        const auto path = localFiles_.isEmpty() ? std::filesystem::path{} : nativePath(directory_);
        probeTask_->submit([this, fen, path, chess960 = chess960_](std::stop_token stop) -> LatestTask::Completion {
            auto result = chesscore::probe_syzygy(fen.toStdString(), chess960, path, stop);
            return [this, result = std::move(result)] {
                using Position = chesscore::TablebasePosition;
                using Result = chesscore::TablebaseResult;
                if (result.position == Position::checkmate) status_ = tr("Checkmate");
                else if (result.position == Position::stalemate) status_ = tr("Stalemate");
                else if (result.position == Position::unsupported) status_ = tr("This position is outside Syzygy coverage.");
                else if (std::ranges::any_of(result.moves, [](const auto& move) { return move.result == Result::unavailable; }))
                    status_ = tr("Some moves need additional tablebase files.");
                else status_ = tr("Results for the side to move.");
                if (result.fifty_move_claim) status_ += tr(" A fifty-move draw can be claimed.");
                for (const auto& move : result.moves)
                    moves_.append({QString::fromStdString(move.san), resultText(move.result), move.from, move.to, move.promotion});
                emit positionUpdated();
            };
        }, [this](const QString& error) { status_ = error; emit positionUpdated(); });
    }
    emit positionUpdated();
}

void BoardSyzygyViewModel::setDirectory(const QString& directory)
{
    if (busy() || directory.isEmpty()) return;
#ifdef _WIN32
    constexpr QChar separator = u';';
#else
    constexpr QChar separator = u':';
#endif
    if (directory.contains(separator)) {
        fileStatus_ = tr("Choose a folder whose path does not contain %1.").arg(separator);
        emit transferUpdated();
        return;
    }
    directory_ = QDir::cleanPath(directory);
    localFiles_.clear();
    QSettings().setValue(QStringLiteral("syzygy/directory"), directory_);
    scan();
}

void BoardSyzygyViewModel::refreshFiles() { if (!busy()) scan(); }

void BoardSyzygyViewModel::scan(QStringList remove)
{
    scanning_ = true;
    refreshPosition(true);
    fileStatus_ = transferStatus_.isEmpty() ? tr("Reading tablebase folder…") : transferStatus_;
    emit filesUpdated();
    filesTask_->submit([this, folder = directory_, remove = std::move(remove)](std::stop_token stop) -> LatestTask::Completion {
        chesscore::reload_syzygy();
        const QDir directory(folder);
        QStringList failures;
        for (const auto& file : remove) {
            if (stop.stop_requested()) return {};
            if (!QFile::remove(directory.filePath(file))) failures.append(file);
        }
        QHash<QString, qint64> files;
        for (const auto& info : directory.entryInfoList({QStringLiteral("*.rtbw"), QStringLiteral("*.rtbz")}, QDir::Files))
            files.insert(info.fileName(), info.size());
        return [this, files = std::move(files), failures = std::move(failures)]() mutable {
            localFiles_ = std::move(files);
            fileStatus_ = failures.isEmpty() ? std::exchange(transferStatus_, {}) : tr("Could not delete %1.").arg(failures.join(QStringLiteral(", ")));
            if (fileStatus_.isEmpty()) fileStatus_ = tr("%n local file(s)", nullptr, static_cast<int>(localFiles_.size()));
            scanning_ = false;
            emit filesUpdated();
            refreshPosition(true);
        };
    }, [this](const QString& error) { scanning_ = false; fileStatus_ = error; emit filesUpdated(); refreshPosition(true); });
}

void BoardSyzygyViewModel::download(const QStringList& names)
{
    if (busy()) return;
    const QSet<QString> selected(names.cbegin(), names.cend());
    QList<services::SyzygyFile> missing;
    for (const auto& file : services::syzygyCatalog()) {
        if (selected.contains(file.name) && !localFiles_.contains(file.name)) missing.append(file);
    }
    if (missing.isEmpty()) return;
    fileStatus_ = tr("Starting download…");
    transferStatus_.clear();
    received_ = total_ = 0;
    downloading_ = true;
    emit filesUpdated();
    downloader_.start(directory_, std::move(missing));
}

void BoardSyzygyViewModel::cancelDownload()
{
    if (!downloading_) return;
    fileStatus_ = transferStatus_ = tr("Cancelling…");
    emit transferUpdated();
    downloader_.cancel();
}

void BoardSyzygyViewModel::deleteFiles(const QStringList& names)
{
    if (busy()) return;
    QStringList local;
    for (const auto& name : names) if (localFiles_.contains(name)) local.append(name);
    if (!local.isEmpty()) scan(local);
}

}
