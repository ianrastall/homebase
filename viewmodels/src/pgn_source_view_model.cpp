#include <ocdb/pgn_source_view_model.hpp>

#include <ocdb/session_store.hpp>

#include "latest_task.hpp"
#include "session_data.hpp"

#include <chesscore/pgn_source.hpp>
#include <chesscore/source_game.hpp>

#include <QAbstractTableModel>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>
#include <QSet>
#include <QTextCursor>
#include <QTimer>

#include <algorithm>
#include <array>
#include <atomic>
#include <map>

namespace {

using chesscore::PgnColumn;
using chesscore::PgnSource;
using Values = ocdb::PgnSourceViewModel::Values;

constexpr int parseInline = 64 * 1024; // Larger games are read on a worker.
constexpr int parseDelay = 200;        // After typing.
constexpr std::size_t displayedValue = 1000;

// Text of any length can come from a file, so measuring it on the GUI thread must have a bound.
QString shortened(std::string_view text)
{
    return text.size() <= displayedValue ? QString::fromUtf8(text) : QString::fromUtf8(text.substr(0, displayedValue)) + QChar(0x2026);
}

std::vector<PgnColumn> valueColumns(Values kind)
{
    switch (kind) {
    case Values::player: return {PgnColumn::white, PgnColumn::black};
    case Values::event: return {PgnColumn::event};
    case Values::site: return {PgnColumn::site};
    case Values::date: return {PgnColumn::date};
    case Values::round: return {PgnColumn::round};
    case Values::eco: return {PgnColumn::eco};
    }
    return {};
}

QString sentence(QString text)
{
    if (!text.isEmpty()) text[0] = text.at(0).toUpper();
    return text;
}

using ocdb::session_data::Step;

// The change that turns one text into another.
Step textStep(quint32 game, const std::string& from, const std::string& to)
{
    const auto shorter = std::min(from.size(), to.size());
    std::size_t prefix = 0;
    while (prefix < shorter && from[prefix] == to[prefix]) ++prefix;
    std::size_t suffix = 0;
    while (suffix < shorter - prefix && from[from.size() - 1 - suffix] == to[to.size() - 1 - suffix]) ++suffix;
    const auto size = [](std::size_t n) { return static_cast<qint64>(n); };
    return {Step::Kind::text, game, size(prefix), size(from.size() - prefix - suffix),
        QByteArray(to.data() + prefix, size(to.size() - prefix - suffix)), {}, 0};
}

void applyStep(const Step& step, std::string& text)
{
    const auto size = static_cast<qint64>(text.size());
    if (step.offset < 0 || step.removed < 0 || step.offset > size || step.removed > size - step.offset)
        throw std::runtime_error("the copy of the changes is damaged");
    text.replace(static_cast<std::size_t>(step.offset), static_cast<std::size_t>(step.removed), step.text.constData(), static_cast<std::size_t>(step.text.size()));
}

// The document's text as UTF-8, with both kinds of positions.
class EditorText {
public:
    explicit EditorText(QString text) : text_(std::move(text))
    {
        bytes_.reserve(static_cast<std::size_t>(text_.size()));
        marks_.push_back({0, 0});
        for (qsizetype i = 0; i < text_.size(); i += units(i)) {
            if (i - marks_.back().position >= 512) marks_.push_back({i, bytes_.size()});
            if (width(i) == 1) {
                bytes_ += static_cast<char>(text_.at(i).unicode());
                continue;
            }
            const auto character = text_.mid(i, units(i)).toUtf8();
            if (static_cast<std::size_t>(character.size()) == width(i)) bytes_.append(character.constData(), width(i));
            else bytes_ += "\xef\xbf\xbd"; // Half a surrogate pair.
        }
    }

    [[nodiscard]] const std::string& bytes() const { return bytes_; }

    [[nodiscard]] std::size_t offset(int position) const
    {
        auto [at, byte] = *(std::ranges::upper_bound(marks_, static_cast<qsizetype>(position), {}, &Mark::position) - 1);
        while (at < position && at < text_.size()) {
            byte += width(at);
            at += units(at);
        }
        return byte;
    }

    [[nodiscard]] int position(std::size_t offset) const
    {
        auto [at, byte] = *(std::ranges::upper_bound(marks_, offset, {}, &Mark::offset) - 1);
        while (byte < offset && at < text_.size()) {
            byte += width(at);
            at += units(at);
        }
        return static_cast<int>(at);
    }

private:
    struct Mark {
        qsizetype position;
        std::size_t offset;
    };

    [[nodiscard]] bool pair(qsizetype i) const
    {
        return text_.at(i).isHighSurrogate() && i + 1 < text_.size() && text_.at(i + 1).isLowSurrogate();
    }
    [[nodiscard]] qsizetype units(qsizetype i) const { return pair(i) ? 2 : 1; }
    [[nodiscard]] std::size_t width(qsizetype i) const
    {
        const auto c = text_.at(i).unicode();
        return c < 0x80 ? 1 : c < 0x800 ? 2 : pair(i) ? 4 : 3;
    }

    QString text_;
    std::string bytes_;
    std::vector<Mark> marks_;
};

struct Parsed {
    EditorText text;
    chesscore::SourceGame game;

    explicit Parsed(QString source, std::stop_token stop = {}) : text(std::move(source)), game(chesscore::read_source_game(text.bytes(), stop)) {}
};

// The text with its exact characters. toPlainText() would turn no-break spaces into spaces.
QString documentText(const QTextDocument& document)
{
    auto text = document.toRawText();
    text.replace(QChar::ParagraphSeparator, u'\n');
    return text;
}

class GamesModel final : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;

    void reset(std::shared_ptr<const PgnSource> source, quint32 count, std::optional<std::vector<std::uint32_t>> rows)
    {
        beginResetModel();
        source_ = std::move(source);
        count_ = count;
        rows_ = std::move(rows);
        endResetModel();
    }

    void grow(quint32 count)
    {
        if (rows_ || count <= count_) return;
        beginInsertRows({}, static_cast<int>(count_), static_cast<int>(count) - 1);
        count_ = count;
        endInsertRows();
    }

    [[nodiscard]] bool arranged() const { return rows_.has_value(); }
    [[nodiscard]] std::optional<std::uint32_t> game(int row) const
    {
        if (row < 0 || row >= rowCount()) return {};
        return rows_ ? (*rows_)[static_cast<std::size_t>(row)] : static_cast<std::uint32_t>(row);
    }
    [[nodiscard]] int row(std::uint32_t game) const
    {
        if (!rows_) return game < count_ ? static_cast<int>(game) : -1;
        const auto found = std::ranges::find(*rows_, game);
        return found == rows_->end() ? -1 : static_cast<int>(found - rows_->begin());
    }
    void update(std::uint32_t game)
    {
        if (const int at = row(game); at >= 0) emit dataChanged(index(at, 0), index(at, columnCount() - 1));
    }
    void updateAll()
    {
        if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        if (parent.isValid()) return 0;
        const auto count = rows_ ? rows_->size() : count_;
        return static_cast<int>(std::min<std::size_t>(count, std::numeric_limits<int>::max()));
    }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(chesscore::pgn_columns) + 1; }

    QVariant data(const QModelIndex& index, int role) const override
    {
        const auto number = game(index.row());
        if (!number || !source_) return {};
        if (index.column() == 0) {
            if (role == Qt::DisplayRole) return source_->modified(*number) ? QStringLiteral("%1 *").arg(*number + 1) : QString::number(*number + 1);
            if (role == Qt::ToolTipRole && source_->modified(*number)) return tr("Changed since the file was saved");
        } else if (role == Qt::DisplayRole) {
            return shortened(source_->value(*number, static_cast<PgnColumn>(index.column() - 1)));
        }
        return {};
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole || section < 0 || section >= columnCount()) return {};
        static const std::array titles{QT_TR_NOOP("Game"), QT_TR_NOOP("White"), QT_TR_NOOP("White Elo"), QT_TR_NOOP("Black"),
            QT_TR_NOOP("Black Elo"), QT_TR_NOOP("Result"), QT_TR_NOOP("Date"), QT_TR_NOOP("Round"), QT_TR_NOOP("Event"),
            QT_TR_NOOP("Site"), QT_TR_NOOP("ECO")};
        return tr(titles[static_cast<std::size_t>(section)]);
    }

private:
    std::shared_ptr<const PgnSource> source_;
    std::optional<std::vector<std::uint32_t>> rows_;
    quint32 count_ = 0;
};

class ProblemsModel final : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;

    void reset(std::shared_ptr<const PgnSource> source, std::vector<chesscore::PgnGameProblem> problems)
    {
        beginResetModel();
        source_ = std::move(source);
        problems_ = std::move(problems);
        endResetModel();
    }
    [[nodiscard]] const std::vector<chesscore::PgnGameProblem>& problems() const { return problems_; }
    // A game that reads correctly again leaves the report.
    bool resolve(std::uint32_t game)
    {
        const auto found = std::ranges::lower_bound(problems_, game, {}, &chesscore::PgnGameProblem::game);
        if (found == problems_.end() || found->game != game) return false;
        const int row = static_cast<int>(found - problems_.begin());
        beginRemoveRows({}, row, row);
        problems_.erase(found);
        endRemoveRows();
        return true;
    }

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(problems_.size()); }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : 4; }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (role != Qt::DisplayRole || index.row() < 0 || index.row() >= rowCount()) return {};
        const auto& problem = problems_[static_cast<std::size_t>(index.row())];
        switch (index.column()) {
        case 0: return problem.game + 1;
        case 1: return sentence(shortened(problem.message));
        case 2: return shortened(source_->value(problem.game, PgnColumn::white));
        default: return shortened(source_->value(problem.game, PgnColumn::black));
        }
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
        return section == 0 ? tr("Game") : section == 1 ? tr("Problem") : section == 2 ? tr("White") : tr("Black");
    }

private:
    std::shared_ptr<const PgnSource> source_;
    std::vector<chesscore::PgnGameProblem> problems_;
};

class ValuesModel final : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;

    void reset(std::vector<chesscore::PgnValue> values)
    {
        beginResetModel();
        values_ = std::move(values);
        endResetModel();
    }
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(values_.size()); }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : 2; }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (index.row() < 0 || index.row() >= rowCount()) return {};
        const auto& value = values_[static_cast<std::size_t>(index.row())];
        if (role == Qt::UserRole) return index.column() == 0 ? QVariant(QString::fromStdString(value.text)) : QVariant(value.games);
        if (role == Qt::TextAlignmentRole && index.column() == 1) return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        if (role != Qt::DisplayRole) return {};
        if (index.column() == 1) return QLocale().toString(value.games);
        return value.text.empty() ? tr("(empty)") : shortened(value.text);
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
        return section == 0 ? tr("Value") : tr("Games");
    }

private:
    std::vector<chesscore::PgnValue> values_;
};

class TagsModel final : public QAbstractTableModel {
public:
    struct Tag {
        QString name;
        QString value;
        bool present;
        bool operator==(const Tag&) const = default;
    };

    TagsModel(ocdb::PgnSourceViewModel& owner) : QAbstractTableModel(&owner), owner_(owner) {}

    void set(std::vector<Tag> tags)
    {
        if (tags == tags_) return;
        if (std::ranges::equal(tags, tags_, {}, &Tag::name, &Tag::name)) {
            // An editor or a selection in the table survives.
            tags_ = std::move(tags);
            emit dataChanged(index(0, 0), index(rowCount() - 1, 1));
            return;
        }
        beginResetModel();
        tags_ = std::move(tags);
        endResetModel();
    }
    [[nodiscard]] const std::vector<Tag>& tags() const { return tags_; }

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(tags_.size()); }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : 2; }
    Qt::ItemFlags flags(const QModelIndex& index) const override
    {
        auto flags = QAbstractTableModel::flags(index);
        if (index.column() == ocdb::PgnSourceViewModel::tagValueColumn && owner_.editable()) flags |= Qt::ItemIsEditable;
        return flags;
    }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (index.row() < 0 || index.row() >= rowCount()) return {};
        const auto& tag = tags_[static_cast<std::size_t>(index.row())];
        if (role == Qt::EditRole) return index.column() == 0 ? tag.name : tag.value;
        if (role != Qt::DisplayRole) return {};
        if (index.column() == 0) return tag.name;
        return tag.value.size() <= static_cast<qsizetype>(displayedValue) ? tag.value : tag.value.left(displayedValue) + QChar(0x2026);
    }
    bool setData(const QModelIndex& index, const QVariant& value, int role) override
    {
        if (role != Qt::EditRole || index.column() != 1 || index.row() >= rowCount()) return false;
        const auto tag = tags_[static_cast<std::size_t>(index.row())];
        const auto text = value.toString();
        if (text == tag.value) return true; // Leaving the editor of a missing tag does not add it.
        const auto error = owner_.setTag(tag.name, text);
        if (!error.isEmpty()) emit owner_.message(error);
        return error.isEmpty();
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
        return section == 0 ? tr("Tag") : tr("Value");
    }

private:
    ocdb::PgnSourceViewModel& owner_;
    std::vector<Tag> tags_;
};

}

struct ocdb::PgnSourceViewModel::State {
    explicit State(PgnSourceViewModel& owner)
        : games(new GamesModel(&owner)), problems(new ProblemsModel(&owner)), values(new ValuesModel(&owner)), tags(new TagsModel(owner)),
          document(new QTextDocument(&owner)), delay(new QTimer(&owner)), poll(new QTimer(&owner)), listTask(owner), valuesTask(owner),
          loadTask(owner), parseTask(owner) {}

    std::shared_ptr<PgnSource> source;
    QString path;
    chesscore::PgnSourceStatus status;

    GamesModel* games;
    ProblemsModel* problems;
    ValuesModel* values;
    TagsModel* tags;
    QTextDocument* document;
    QTimer* delay;
    QTimer* poll;

    Job job = Job::none;
    bool cancelling = false;
    std::atomic<quint64> done = 0;
    std::atomic<quint64> total = 0;

    QString filter;
    std::optional<std::pair<Values, QString>> value;
    int sortColumn = -1;
    bool descending = false;
    bool listing = false;

    Values valuesKind = Values::player;
    QString valuesFilter;
    bool valuesActive = false;

    std::optional<std::uint32_t> game;
    std::optional<std::uint32_t> loadingGame;
    std::optional<std::uint32_t> reopen; // After a scan.
    chesscore::PgnSourceGame opened;
    bool exact = true; // The document can hold every character of the game.
    bool replacing = false;
    bool uncommitted = false;
    int seenRevision = -1; // The last one that came from loading or has been scheduled.

    std::shared_ptr<const Parsed> parsed;
    int parsedRevision = -1;
    std::optional<std::size_t> focus; // Select the move here after the next parse.
    std::size_t move = 0;
    int caret = 0;
    bool selecting = false;
    PreviewBoardPosition position;

    ocdb::SessionStore* session = nullptr;
    bool copied = false;       // The session has a copy of the edits.
    QSet<quint32> copiedGames; // Those whose text before the edits is in it.
    std::optional<ocdb::session_data::Source> restoring;

    void copy(const Step& step)
    {
        if (!session) return;
        if (!copied) session->write(ocdb::SessionStore::Part::source, ocdb::session_data::encodeHeader({path, {}}));
        copied = true;
        session->append(ocdb::SessionStore::Part::source, ocdb::session_data::encode(step));
    }

    LatestTask listTask;
    LatestTask valuesTask;
    LatestTask loadTask;
    LatestTask parseTask;
    std::jthread worker; // The last member, so that it ends first.
};

ocdb::PgnSourceViewModel::PgnSourceViewModel(QObject* parent, SessionStore* session) : QObject(parent), state_(std::make_unique<State>(*this))
{
    auto& s = *state_;
    s.session = session;
    s.delay->setSingleShot(true);
    s.delay->setInterval(parseDelay);
    connect(s.delay, &QTimer::timeout, this, [this] {
        commit();
        parse();
    });
    s.poll->setInterval(100);
    connect(s.poll, &QTimer::timeout, this, [this] {
        auto& state = *state_;
        if (state.job == Job::indexing && state.source) {
            state.status = state.source->status();
            state.games->grow(state.status.games);
            if (!state.game && !state.loadingGame && !state.reopen && state.status.games > 0) openGame(0);
        }
        emit changed();
    });
    // contentsChange() would need a layout, which belongs to the view.
    connect(s.document, &QTextDocument::contentsChanged, this, [this] {
        if (!state_->replacing && state_->document->revision() != state_->seenRevision) schedule();
    });
}

ocdb::PgnSourceViewModel::~PgnSourceViewModel() = default;

QString ocdb::PgnSourceViewModel::path() const { return state_->path; }
quint32 ocdb::PgnSourceViewModel::gameCount() const { return state_->status.games; }
quint32 ocdb::PgnSourceViewModel::modifiedGames() const { return state_->source ? state_->source->status().modified : 0; }
ocdb::PgnSourceViewModel::Job ocdb::PgnSourceViewModel::job() const { return state_->job; }
QAbstractItemModel* ocdb::PgnSourceViewModel::games() const { return state_->games; }
QAbstractItemModel* ocdb::PgnSourceViewModel::problems() const { return state_->problems; }
QAbstractItemModel* ocdb::PgnSourceViewModel::tags() const { return state_->tags; }
QAbstractItemModel* ocdb::PgnSourceViewModel::values() const { return state_->values; }
QTextDocument* ocdb::PgnSourceViewModel::document() const { return state_->document; }
bool ocdb::PgnSourceViewModel::listing() const { return state_->listing; }
ocdb::PgnSourceViewModel::Values ocdb::PgnSourceViewModel::valuesKind() const { return state_->valuesKind; }

QString ocdb::PgnSourceViewModel::encoding() const
{
    const auto& status = state_->status;
    if (status.windows1252) return status.utf8 ? tr("Mixed UTF-8 and Windows-1252") : tr("Windows-1252");
    return status.utf8 ? tr("UTF-8") : tr("ASCII");
}

int ocdb::PgnSourceViewModel::permille() const
{
    const auto total = state_->total.load();
    return total == 0 ? -1 : static_cast<int>(std::min(1000.0, 1000.0 * static_cast<double>(state_->done.load()) / static_cast<double>(total)));
}

QString ocdb::PgnSourceViewModel::jobText() const
{
    const QLocale locale;
    const auto done = state_->done.load();
    const auto total = state_->total.load();
    const auto bytes = [&] {
        return tr("%1 of %2").arg(locale.formattedDataSize(static_cast<qint64>(done), 1), locale.formattedDataSize(static_cast<qint64>(total), 1));
    };
    switch (state_->job) {
    case Job::none: return {};
    case Job::opening: return tr("Opening file…");
    case Job::indexing: return total == 0 ? tr("Reading games…") : tr("Reading games: %1").arg(bytes());
    case Job::checking: return tr("Checking games: %1 of %2").arg(locale.toString(done), locale.toString(total));
    case Job::saving: return total == 0 ? tr("Saving…") : tr("Saving: %1").arg(bytes());
    case Job::changing: return tr("Changing games…");
    }
    return {};
}

// One job at a time. Its completion always runs, also after a cancel, because a save can finish first.
void ocdb::PgnSourceViewModel::startJob(Job job, std::function<std::function<void()>(std::stop_token, const std::function<void(quint64, quint64)>&)> work)
{
    auto& s = *state_;
    s.job = job;
    s.cancelling = false;
    s.done = 0;
    s.total = 0;
    s.worker = std::jthread([this, work = std::move(work)](std::stop_token stop) {
        std::function<void()> complete;
        try {
            complete = work(stop, [this](quint64 done, quint64 total) {
                state_->total = total;
                state_->done = done;
            });
        } catch (const std::exception& error) {
            complete = [this, text = QString::fromUtf8(error.what())] { emit message(sentence(text)); };
        }
        QMetaObject::invokeMethod(this, [this, complete = std::move(complete)] {
            state_->job = Job::none;
            state_->poll->stop();
            complete();
            emit changed();
        }, Qt::QueuedConnection);
    });
    s.poll->start();
    emit changed();
}

void ocdb::PgnSourceViewModel::cancel()
{
    if (state_->job == Job::none) return;
    state_->cancelling = true;
    state_->worker.request_stop();
}

void ocdb::PgnSourceViewModel::open(const QString& path)
{
    if (busy()) {
        emit message(tr("Wait for the current job to finish, or cancel it."));
        return;
    }
    const auto file = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    startJob(Job::opening, [this, file](std::stop_token, const auto&) -> std::function<void()> {
        auto opened = PgnSource::open(file.toStdWString());
        if (!opened) return [this, error = QString::fromUtf8(opened.error())] {
            emit message(sentence(error));
            recoverEdits();
        };
        return [this, file, source = std::move(*opened)] {
            auto& s = *state_;
            if (s.cancelling) {
                emit message(tr("Opening was cancelled."));
                recoverEdits();
                return;
            }
            clearCopy();
            s.source = source;
            s.path = file;
            s.filter.clear();
            s.value.reset();
            s.sortColumn = -1;
            s.reopen.reset();
            s.values->reset({});
            startScan();
        };
    });
}

void ocdb::PgnSourceViewModel::closeFile()
{
    if (busy()) {
        cancel(); // Stopping the index closes the file.
        return;
    }
    auto& s = *state_;
    clearCopy();
    s.source.reset();
    s.path.clear();
    s.filter.clear();
    s.value.reset();
    s.sortColumn = -1;
    s.reopen.reset();
    s.valuesTask.cancel();
    s.values->reset({});
    resetGames();
    emit changed();
}

void ocdb::PgnSourceViewModel::resetGames()
{
    auto& s = *state_;
    s.listTask.cancel();
    s.loadTask.cancel();
    s.parseTask.cancel();
    s.delay->stop();
    s.listing = false;
    s.status = {};
    s.game.reset();
    s.loadingGame.reset();
    s.parsed.reset();
    s.parsedRevision = -1;
    s.uncommitted = false;
    s.focus.reset();
    s.move = 0;
    s.tags->set({});
    s.problems->reset(s.source, {});
    s.games->reset(s.source, 0, {});
    s.replacing = true;
    s.document->setPlainText({});
    s.replacing = false;
    emit gameReplaced();
    emit gameChanged();
    emit positionChanged();
    emit listChanged();
}

void ocdb::PgnSourceViewModel::startScan()
{
    auto& s = *state_;
    resetGames();
    startJob(Job::indexing, [this, source = s.source](std::stop_token stop, const auto& observer) -> std::function<void()> {
        auto scanned = source->scan(stop, observer);
        return [this, scanned] {
            auto& state = *state_;
            if (!scanned) {
                emit message(state.cancelling ? tr("Opening was cancelled.") : sentence(QString::fromUtf8(scanned.error())));
                closeFile(); // An incomplete index cannot be saved.
                recoverEdits();
                return;
            }
            state.status = state.source->status();
            state.games->grow(state.status.games);
            if (state.restoring) {
                replayEdits();
                return;
            }
            emit message(tr("%1 games opened").arg(QLocale().toString(state.status.games)));
            if (state.reopen && state.status.games > 0) openGame(std::min(*state.reopen, state.status.games - 1));
            else if (!state.game && !state.loadingGame && state.status.games > 0) openGame(0);
            state.reopen.reset();
            if (!state.filter.isEmpty() || state.value || state.sortColumn >= 0) refreshList();
            emit listChanged();
            refreshValues();
        };
    });
}

void ocdb::PgnSourceViewModel::clearCopy()
{
    auto& s = *state_;
    if (s.restoring) return; // It is still needed.
    s.copiedGames.clear();
    if (s.session && std::exchange(s.copied, false)) s.session->remove(SessionStore::Part::source);
}

bool ocdb::PgnSourceViewModel::restoring() const { return state_->restoring.has_value(); }

void ocdb::PgnSourceViewModel::restoreUnsaved(const QByteArray& edits)
{
    auto& s = *state_;
    auto restored = session_data::readSource(edits);
    if (!restored || restoring()) return;
    if (busy() || modified()) {
        emit message(tr("Save or discard the current changes first."));
        return;
    }
    if (s.session) s.session->write(SessionStore::Part::source, edits);
    s.copied = true;
    s.restoring = std::move(restored);
    open(s.restoring->path);
}

void ocdb::PgnSourceViewModel::replayEdits()
{
    auto& s = *state_;
    startJob(Job::changing, [this, source = s.source, steps = s.restoring->steps](std::stop_token stop, const auto&) -> std::function<void()> {
        QString error;
        std::optional<quint32> last;
        try {
            for (const auto& step : steps) {
                if (stop.stop_requested()) throw std::runtime_error("cancelled");
                const auto read = [&] {
                    auto game = source->read(step.game);
                    if (!game) throw std::runtime_error(game.error());
                    return std::move(*game);
                };
                switch (step.kind) {
                case Step::Kind::open:
                    if (read().text != step.text.toStdString()) throw std::runtime_error("the file has changed");
                    break;
                case Step::Kind::text: {
                    auto game = read();
                    auto text = game.text;
                    applyStep(step, text);
                    source->edit(step.game, game, text);
                    last = step.game;
                    break;
                }
                case Step::Kind::value:
                    if (const auto changed = source->change_value(valueColumns(static_cast<Values>(step.values)), step.text.toStdString(), step.to.toStdString(), stop); !changed)
                        throw std::runtime_error(changed.error());
                    break;
                case Step::Kind::undo: source->undo_change(); break;
                }
            }
        } catch (const std::exception& problem) {
            error = QString::fromUtf8(problem.what());
        }
        return [this, error, last] {
            auto& state = *state_;
            if (!error.isEmpty()) {
                closeFile();
                recoverEdits();
                return;
            }
            state.restoring.reset();
            state.status = state.source->status();
            state.games->updateAll();
            emit message(tr("Restored unsaved changes in %1 games").arg(QLocale().toString(state.status.modified)));
            if (last) loadGame(*last);
            else if (state.status.games > 0) loadGame(state.game.value_or(0));
            emit listChanged();
            refreshValues();
        };
    });
}

// Writes the edited games to a new file when they cannot be put back.
void ocdb::PgnSourceViewModel::recoverEdits()
{
    auto& s = *state_;
    if (!s.restoring) return;
    const auto edits = std::move(*std::exchange(s.restoring, {}));
    if (!s.session) return;
    const auto name = QFileInfo(edits.path).fileName();
    startJob(Job::saving, [this, edits, name, target = s.session->recoveredFile(name)](std::stop_token, const auto&) -> std::function<void()> {
        std::map<quint32, std::pair<std::string, std::string>> games; // Before and after.
        for (const auto& step : edits.steps) {
            if (step.kind == Step::Kind::open) {
                const auto text = step.text.toStdString();
                if (const auto [game, added] = games.try_emplace(step.game, text, text); !added) game->second.second = text;
            } else if (step.kind == Step::Kind::text) {
                if (const auto game = games.find(step.game); game != games.end()) applyStep(step, game->second.second);
            }
        }
        std::erase_if(games, [](const auto& game) { return game.second.first == game.second.second || game.second.second.empty(); });
        if (!games.empty()) {
            QSaveFile file(target);
            if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !file.open(QIODevice::WriteOnly))
                throw std::runtime_error("the edited games could not be written to " + target.toStdString());
            for (const auto& [number, texts] : games) {
                file.write(texts.second.data(), static_cast<qint64>(texts.second.size()));
                file.write("\n\n");
            }
            if (!file.commit()) throw std::runtime_error("the edited games could not be written to " + target.toStdString());
        }
        return [this, name, target, count = games.size()] {
            clearCopy();
            if (count == 0) {
                emit message(tr("The changes to %1 could not be restored, because the file is different now.").arg(name));
                return;
            }
            open(target);
            emit recovered(tr("The changes do not fit %1 any more. The edited games are in this new file.").arg(name));
        };
    });
}

void ocdb::PgnSourceViewModel::save(const QString& destination)
{
    auto& s = *state_;
    if (!s.source || busy()) return;
    commit();
    s.loadTask.cancel();
    s.loadingGame.reset();
    const auto target = destination.isEmpty() ? s.path : QDir::cleanPath(QFileInfo(destination).absoluteFilePath());
    startJob(Job::saving, [this, source = s.source, target](std::stop_token stop, const auto& observer) -> std::function<void()> {
        auto saved = source->save(target.toStdWString(), stop, observer);
        return [this, saved, target] {
            auto& state = *state_;
            if (!saved) {
                emit message(state.cancelling ? tr("Saving was cancelled. The file is unchanged.")
                    : tr("The file was not saved: %1").arg(QString::fromUtf8(saved.error())));
                return;
            }
            state.path = target;
            clearCopy();
            state.status = state.source->status();
            state.games->updateAll();
            if (state.game) state.opened.file = state.opened.bytes;
            emit message(tr("Saved %1").arg(QFileInfo(target).fileName()));
            if (*saved) {
                state.reopen = state.game;
                startScan();
            }
        };
    });
}

void ocdb::PgnSourceViewModel::check()
{
    auto& s = *state_;
    if (!s.source || busy()) return;
    commit();
    startJob(Job::checking, [this, source = s.source](std::stop_token stop, const auto& observer) -> std::function<void()> {
        auto problems = source->check(stop, observer);
        return [this, source, problems = std::move(problems)]() mutable {
            auto& state = *state_;
            if (!problems) {
                emit message(state.cancelling ? tr("The check was cancelled.") : sentence(QString::fromUtf8(problems.error())));
                return;
            }
            const auto count = static_cast<int>(problems->size());
            state.problems->reset(source, std::move(*problems));
            emit message(count == 0 ? tr("Every game reads correctly.") : tr("%n games have problems", nullptr, count));
        };
    });
}

QString ocdb::PgnSourceViewModel::checkText() const
{
    const auto count = state_->problems->rowCount();
    return count == 0 ? tr("No problems listed. Check File reads every game.") : tr("%1 games have problems").arg(QLocale().toString(count));
}

void ocdb::PgnSourceViewModel::openProblem(int row)
{
    const auto& problems = state_->problems->problems();
    if (row < 0 || row >= static_cast<int>(problems.size())) return;
    const auto game = problems[static_cast<std::size_t>(row)].game;
    if (state_->game == game && !state_->loadingGame) showProblem();
    else openGame(game);
}

QString ocdb::PgnSourceViewModel::listText() const
{
    const QLocale locale;
    if (!state_->source) return tr("No file open");
    if (state_->listing) return tr("Finding games…");
    const auto shown = state_->games->rowCount();
    if (!state_->games->arranged() || shown == static_cast<int>(state_->status.games)) return tr("%1 games").arg(locale.toString(state_->status.games));
    return tr("%1 of %2 games").arg(locale.toString(shown), locale.toString(state_->status.games));
}

QString ocdb::PgnSourceViewModel::valueFilter() const { return state_->value ? state_->value->second : QString{}; }

void ocdb::PgnSourceViewModel::setFilter(const QString& text)
{
    if (state_->filter == text.simplified()) return;
    state_->filter = text.simplified();
    refreshList();
}

void ocdb::PgnSourceViewModel::setSort(int column, bool descending)
{
    state_->sortColumn = column;
    state_->descending = descending;
    refreshList();
}

void ocdb::PgnSourceViewModel::showValue(Values kind, const QString& value)
{
    state_->value = {kind, value};
    refreshList();
}

void ocdb::PgnSourceViewModel::clearValueFilter()
{
    if (!state_->value) return;
    state_->value.reset();
    refreshList();
}

void ocdb::PgnSourceViewModel::refreshList()
{
    auto& s = *state_;
    if (!s.source) return;
    if (s.filter.isEmpty() && !s.value && s.sortColumn < 0) {
        s.listTask.cancel();
        s.listing = false;
        s.status = s.source->status();
        s.games->reset(s.source, s.status.games, {});
        emit listChanged();
        return;
    }
    // An index in progress lists again when it is complete.
    if (s.job == Job::indexing) return;
    commit();
    chesscore::PgnListRequest request;
    request.text = s.filter.toStdString();
    if (s.value) {
        request.columns = valueColumns(s.value->first);
        request.value = s.value->second.toStdString();
    }
    if (s.sortColumn > 0) request.sort = static_cast<PgnColumn>(s.sortColumn - 1);
    request.descending = s.descending;
    const bool reversed = s.sortColumn == 0 && s.descending;
    s.listing = true;
    emit listChanged();
    const auto failed = [this](const QString& error) {
        state_->listing = false;
        emit message(sentence(error));
        emit listChanged();
    };
    s.listTask.submit([this, source = s.source, request = std::move(request), reversed, failed](std::stop_token stop) -> LatestTask::Completion {
        auto rows = source->list(request, stop);
        if (!rows) return [failed, error = QString::fromUtf8(rows.error())] { failed(error); };
        if (reversed) std::ranges::reverse(*rows);
        return [this, source, rows = std::make_shared<std::vector<std::uint32_t>>(std::move(*rows))] {
            state_->listing = false;
            state_->games->reset(source, state_->status.games, std::move(*rows));
            emit listChanged();
        };
    }, failed);
}

qint64 ocdb::PgnSourceViewModel::currentGame() const { return state_->game ? static_cast<qint64>(*state_->game) : -1; }
int ocdb::PgnSourceViewModel::currentRow() const
{
    const auto& game = state_->loadingGame ? state_->loadingGame : state_->game;
    return game ? state_->games->row(*game) : -1;
}

void ocdb::PgnSourceViewModel::openRow(int row)
{
    if (const auto game = state_->games->game(row)) openGame(*game);
}

void ocdb::PgnSourceViewModel::openGame(quint32 game)
{
    auto& s = *state_;
    if (!s.source || s.job == Job::saving || s.job == Job::changing || s.loadingGame == game || (!s.loadingGame && s.game == game)) return;
    commit();
    loadGame(game);
}

void ocdb::PgnSourceViewModel::loadGame(quint32 game)
{
    auto& s = *state_;
    s.parseTask.cancel();
    s.delay->stop();
    s.loadingGame = game;
    emit changed();
    const auto failed = [this](const QString& error) {
        state_->loadingGame.reset();
        emit message(sentence(error));
        emit listChanged(); // The list selects the game that stays open.
        emit changed();
        parse();
    };
    s.loadTask.submit([this, source = s.source, game, failed](std::stop_token stop) -> LatestTask::Completion {
        auto opened = source->read(game);
        if (!opened) return [failed, error = QString::fromUtf8(opened.error())] { failed(error); };
        auto text = QString::fromUtf8(opened->text);
        auto parsed = std::make_shared<const Parsed>(text, stop);
        return [this, game, parsed, text, opened = std::make_shared<chesscore::PgnSourceGame>(std::move(*opened))] {
            auto& state = *state_;
            state.loadingGame.reset();
            state.game = game;
            state.opened = std::move(*opened);
            state.replacing = true;
            state.document->setPlainText(text);
            state.document->clearUndoRedoStacks();
            state.replacing = false;
            state.seenRevision = state.document->revision();
            state.exact = documentText(*state.document).toUtf8().toStdString() == state.opened.text;
            state.uncommitted = false;
            state.caret = 0;
            state.focus.reset();
            emit gameReplaced();
            if (!state.exact) emit message(tr("This game contains characters that cannot be edited here. It opens for reading only."));
            accept(parsed);
            if (parsed->game.problem) showProblem();
            else select(0);
            emit listChanged();
            emit changed();
        };
    }, failed);
}

bool ocdb::PgnSourceViewModel::editable() const
{
    const auto& s = *state_;
    return s.source && s.game && !s.loadingGame && !s.restoring && s.exact && s.job != Job::saving && s.job != Job::changing;
}

bool ocdb::PgnSourceViewModel::currentModified() const { return state_->source && state_->game && (state_->uncommitted || state_->source->modified(*state_->game)); }

void ocdb::PgnSourceViewModel::revertGame()
{
    if (!editable()) return;
    // An ordinary edit, so it can be undone.
    QTextCursor cursor(state_->document);
    cursor.select(QTextCursor::Document);
    cursor.insertText(QString::fromStdString(chesscore::pgn_display_text(state_->opened.file)));
    commit();
    parse();
}

void ocdb::PgnSourceViewModel::deleteGame()
{
    if (!editable()) return;
    QTextCursor cursor(state_->document);
    cursor.select(QTextCursor::Document);
    cursor.removeSelectedText();
    commit();
    parse();
    emit message(tr("The game will be deleted when you save the file."));
}

void ocdb::PgnSourceViewModel::schedule()
{
    auto& s = *state_;
    if (!s.game) return;
    s.seenRevision = s.document->revision();
    s.uncommitted = true;
    s.delay->start();
    emit changed();
}

void ocdb::PgnSourceViewModel::commit()
{
    auto& s = *state_;
    if (!s.uncommitted || !s.source || !s.game) return;
    s.uncommitted = false;
    const auto kind = s.opened.kind;
    const EditorText text(documentText(*s.document));
    const auto before = s.opened.text;
    s.source->edit(*s.game, s.opened, text.bytes());
    if (s.opened.text != before) {
        if (!s.copiedGames.contains(*s.game)) s.copy({Step::Kind::open, *s.game, 0, 0, QByteArray::fromStdString(before), {}, 0});
        s.copiedGames.insert(*s.game);
        s.copy(textStep(*s.game, before, s.opened.text));
        if (!modified() && !s.source->can_undo_change()) clearCopy();
    }
    if (kind == chesscore::PgnTextKind::windows1252 && s.opened.kind == chesscore::PgnTextKind::utf8)
        emit message(tr("This game is now stored as UTF-8, because Windows-1252 has no such character."));
    s.games->update(*s.game);
    emit changed();
}

void ocdb::PgnSourceViewModel::parse()
{
    auto& s = *state_;
    s.delay->stop();
    if (!s.game || s.loadingGame) return;
    const int revision = s.document->revision();
    auto text = documentText(*s.document);
    if (text.size() <= parseInline) {
        s.parseTask.cancel();
        accept(std::make_shared<const Parsed>(std::move(text)));
        return;
    }
    s.parseTask.submit([this, text = std::move(text), revision](std::stop_token stop) -> LatestTask::Completion {
        auto parsed = std::make_shared<const Parsed>(text, stop);
        return [this, parsed, revision] { if (revision == state_->document->revision()) accept(parsed); };
    }, [this](const QString& error) { emit message(sentence(error)); });
}

void ocdb::PgnSourceViewModel::accept(std::shared_ptr<const void> value)
{
    auto& s = *state_;
    s.parsed = std::static_pointer_cast<const Parsed>(std::move(value));
    s.parsedRevision = s.document->revision();
    const auto& game = s.parsed->game;

    std::vector<TagsModel::Tag> tags;
    for (const char* name : {"Event", "Site", "Date", "Round", "White", "Black", "Result"}) tags.push_back({QString::fromLatin1(name), {}, false});
    for (const auto& tag : game.tags) {
        const auto name = QString::fromStdString(tag.name);
        const auto found = std::ranges::find(tags, name, &TagsModel::Tag::name);
        if (found == tags.end()) tags.push_back({name, QString::fromStdString(tag.value), true});
        else if (!found->present) *found = {name, QString::fromStdString(tag.value), true};
    }
    const bool tagsChanged = tags != s.tags->tags();
    s.tags->set(std::move(tags));
    if (tagsChanged) refreshValues();
    if (!game.problem) s.problems->resolve(*s.game);
    emit gameChanged();

    if (s.focus) {
        const auto focus = *std::exchange(s.focus, {});
        select(focus == 0 ? 0 : game.move_at(focus));
    } else {
        setCaret(s.caret);
    }
}

bool ocdb::PgnSourceViewModel::ready()
{
    auto& s = *state_;
    if (!editable()) return false;
    if (s.parsed && s.parsedRevision == s.document->revision() && !s.uncommitted) return true;
    commit();
    parse();
    if (s.parsedRevision == s.document->revision()) return true;
    emit message(tr("This large game is still being read. Try again in a moment."));
    return false;
}

void ocdb::PgnSourceViewModel::apply(const void* value)
{
    auto& s = *state_;
    const auto& change = *static_cast<const chesscore::SourceChange*>(value);
    if (change.edits.empty()) return;
    const auto parsed = s.parsed; // Offsets belong to this text.
    QTextCursor cursor(s.document);
    cursor.beginEditBlock();
    for (auto edit = change.edits.rbegin(); edit != change.edits.rend(); ++edit) {
        cursor.setPosition(parsed->text.position(edit->span.begin));
        cursor.setPosition(parsed->text.position(edit->span.end), QTextCursor::KeepAnchor);
        cursor.insertText(QString::fromStdString(edit->text));
    }
    cursor.endEditBlock();
    s.focus = change.focus;
    commit();
    parse();
}

const ocdb::PreviewBoardPosition* ocdb::PgnSourceViewModel::position() const
{
    return state_->parsed && state_->move < state_->parsed->game.moves.size() ? &state_->position : nullptr;
}

QString ocdb::PgnSourceViewModel::positionText() const
{
    if (!position()) return {};
    const auto& position = state_->parsed->game.moves[state_->move].position;
    const auto side = position.white_to_move ? tr("White to move") : tr("Black to move");
    if (state_->move == 0) return tr("Start · %1").arg(side);
    return QStringLiteral("%1%2 %3 · %4").arg(position.move_number).arg(position.white_to_move ? QStringLiteral("...") : QStringLiteral("."),
        QString::fromStdString(position.san), side);
}

QString ocdb::PgnSourceViewModel::problem() const
{
    return state_->parsed && state_->parsed->game.problem ? sentence(shortened(state_->parsed->game.problem->message)) : QString{};
}

int ocdb::PgnSourceViewModel::problemPosition() const
{
    return state_->parsed && state_->parsed->game.problem ? state_->parsed->text.position(state_->parsed->game.problem->offset) : -1;
}

QString ocdb::PgnSourceViewModel::outOfDate() const
{
    const auto at = problemPosition();
    return at >= 0 && state_->caret >= at ? tr("The board is out of date. %1.").arg(problem()) : QString{};
}

void ocdb::PgnSourceViewModel::showProblem()
{
    const auto at = problemPosition();
    if (at < 0) return;
    state_->selecting = true;
    emit selectionRequested(at, at);
    state_->selecting = false;
    setCaret(at);
}

void ocdb::PgnSourceViewModel::setCaret(int position)
{
    auto& s = *state_;
    if (s.selecting) return;
    s.caret = position;
    if (!s.parsed) return;
    const auto& game = s.parsed->game;
    s.move = game.moves.empty() ? 0 : game.move_at(s.parsed->text.offset(position));
    if (!game.moves.empty()) {
        const auto& board = game.moves[s.move].position;
        s.position = {QByteArray(board.pieces.data(), static_cast<qsizetype>(board.pieces.size())),
            QByteArray::fromStdString(board.fen), board.white_to_move, board.from, board.to};
    }
    emit positionChanged();
}

void ocdb::PgnSourceViewModel::select(std::size_t move)
{
    auto& s = *state_;
    if (!s.parsed || move >= s.parsed->game.moves.size()) return;
    const auto& game = s.parsed->game;
    int begin = 0;
    int end = 0;
    if (move != 0) {
        begin = s.parsed->text.position(game.moves[move].san.begin);
        end = s.parsed->text.position(game.moves[move].san.end);
    } else if (game.moves.size() > 1 && game.moves[1].begin > 0) {
        begin = end = s.parsed->text.position(game.moves[1].begin) - 1;
    }
    s.selecting = true;
    emit selectionRequested(begin, end);
    s.selecting = false;
    setCaret(begin);
    if (s.move != move) {
        // Nothing precedes the first move, so no caret stands for the start.
        s.move = move;
        const auto& board = game.moves[move].position;
        s.position = {QByteArray(board.pieces.data(), static_cast<qsizetype>(board.pieces.size())),
            QByteArray::fromStdString(board.fen), board.white_to_move, board.from, board.to};
        emit positionChanged();
    }
}

ocdb::PgnSourceViewModel::MoveResult ocdb::PgnSourceViewModel::playMove(int from, int to, char promotion)
{
    auto& s = *state_;
    if (!ready()) return MoveResult::illegal;
    const auto& game = s.parsed->game;
    if (game.problem) {
        emit message(tr("Correct the problem in the source before you play moves."));
        return MoveResult::illegal;
    }
    const auto change = chesscore::play_source_move(s.parsed->text.bytes(), game, s.move, from, to, promotion);
    if (!change) return change.error() == chesscore::BoardMoveError::promotion_required ? MoveResult::promotionRequired : MoveResult::illegal;
    if (change->edits.empty()) select(game.move_at(change->focus));
    else apply(&*change);
    return MoveResult::played;
}

bool ocdb::PgnSourceViewModel::canGoBack() const { return position() && state_->move != 0; }
bool ocdb::PgnSourceViewModel::canGoForward() const { return position() && !state_->parsed->game.moves[state_->move].children.empty(); }
void ocdb::PgnSourceViewModel::first() { select(0); }
void ocdb::PgnSourceViewModel::previous()
{
    if (canGoBack()) select(state_->parsed->game.moves[state_->move].parent);
}
void ocdb::PgnSourceViewModel::next()
{
    if (canGoForward()) select(state_->parsed->game.moves[state_->move].children.front());
}
void ocdb::PgnSourceViewModel::last()
{
    if (!canGoForward()) return;
    auto move = state_->move;
    while (!state_->parsed->game.moves[move].children.empty()) move = state_->parsed->game.moves[move].children.front();
    select(move);
}

bool ocdb::PgnSourceViewModel::canAnnotate() const { return editable() && position() && !state_->parsed->game.problem; }
bool ocdb::PgnSourceViewModel::onMove() const { return canAnnotate() && state_->move != 0; }
QString ocdb::PgnSourceViewModel::comment() const { return position() ? QString::fromStdString(chesscore::source_comment(state_->parsed->game, state_->move)) : QString{}; }
int ocdb::PgnSourceViewModel::symbol() const { return position() ? chesscore::source_symbol(state_->parsed->game, state_->move) : 0; }

QString ocdb::PgnSourceViewModel::setComment(const QString& text)
{
    if (!ready()) return tr("The game cannot be edited now.");
    const auto change = chesscore::set_source_comment(state_->parsed->text.bytes(), state_->parsed->game, state_->move, text.toStdString());
    if (!change) return sentence(QString::fromStdString(change.error())) + u'.';
    apply(&*change);
    return {};
}

void ocdb::PgnSourceViewModel::setSymbol(int nag)
{
    if (!ready()) return;
    const auto change = chesscore::set_source_symbol(state_->parsed->text.bytes(), state_->parsed->game, state_->move, nag);
    if (change) apply(&*change);
    else emit message(sentence(QString::fromStdString(change.error())) + u'.');
}

void ocdb::PgnSourceViewModel::deleteLine()
{
    if (!ready()) return;
    const auto change = chesscore::delete_source_line(state_->parsed->text.bytes(), state_->parsed->game, state_->move);
    if (change) apply(&*change);
    else emit message(sentence(QString::fromStdString(change.error())) + u'.');
}

QString ocdb::PgnSourceViewModel::setTag(const QString& name, const QString& value)
{
    if (!ready()) return tr("The game cannot be edited now.");
    auto change = chesscore::set_source_tag(state_->parsed->text.bytes(), state_->parsed->game, name.toStdString(), value.toStdString());
    if (!change) return sentence(QString::fromStdString(change.error())) + u'.';
    apply(&*change);
    return {};
}

bool ocdb::PgnSourceViewModel::canRemoveTag(int row) const
{
    const auto& tags = state_->tags->tags();
    return editable() && row >= 0 && row < static_cast<int>(tags.size()) && tags[static_cast<std::size_t>(row)].present;
}

void ocdb::PgnSourceViewModel::removeTag(int row)
{
    if (!canRemoveTag(row) || !ready()) return;
    const auto name = state_->tags->tags()[static_cast<std::size_t>(row)].name.toStdString();
    if (const auto change = chesscore::remove_source_tag(state_->parsed->text.bytes(), state_->parsed->game, name)) apply(&*change);
}

void ocdb::PgnSourceViewModel::setValuesActive(bool active)
{
    if (state_->valuesActive == active) return;
    state_->valuesActive = active;
    refreshValues();
}

void ocdb::PgnSourceViewModel::setValues(Values kind, const QString& filter)
{
    if (state_->valuesKind == kind && state_->valuesFilter == filter.trimmed()) return;
    state_->valuesKind = kind;
    state_->valuesFilter = filter.trimmed();
    refreshValues();
}

void ocdb::PgnSourceViewModel::refreshValues()
{
    auto& s = *state_;
    if (!s.valuesActive || !s.source || s.job == Job::indexing) return;
    const auto failed = [this](const QString& error) { emit message(sentence(error)); };
    s.valuesTask.submit([this, source = s.source, columns = valueColumns(s.valuesKind), filter = s.valuesFilter, failed](std::stop_token stop) -> LatestTask::Completion {
        auto values = source->values(columns, stop);
        if (!values) return [failed, error = QString::fromUtf8(values.error())] { failed(error); };
        if (!filter.isEmpty())
            std::erase_if(*values, [&](const auto& value) { return !QString::fromStdString(value.text).contains(filter, Qt::CaseInsensitive); });
        return [this, values = std::make_shared<std::vector<chesscore::PgnValue>>(std::move(*values))] { state_->values->reset(std::move(*values)); };
    }, failed);
}

void ocdb::PgnSourceViewModel::changeValue(const QString& from, const QString& to)
{
    auto& s = *state_;
    if (!s.source || busy()) return;
    commit();
    startJob(Job::changing, [this, source = s.source, kind = s.valuesKind, from = from.toStdString(), to = to.toStdString()](std::stop_token stop, const auto&) -> std::function<void()> {
        const auto changed = source->change_value(valueColumns(kind), from, to, stop);
        return [this, changed, kind, from, to] {
            if (!changed) {
                emit message(sentence(QString::fromUtf8(changed.error())));
                return;
            }
            emit message(tr("Changed %1 games").arg(QLocale().toString(*changed)));
            if (*changed != 0) {
                state_->copy({Step::Kind::value, 0, 0, 0, QByteArray::fromStdString(from), QByteArray::fromStdString(to), static_cast<qint32>(kind)});
                state_->copiedGames.clear(); // The next edit of a game starts from its new text.
            }
            state_->games->updateAll();
            if (state_->game) loadGame(*state_->game);
            refreshValues();
        };
    });
}

bool ocdb::PgnSourceViewModel::canUndoChange() const { return state_->source && !busy() && state_->source->can_undo_change(); }

void ocdb::PgnSourceViewModel::undoChange()
{
    auto& s = *state_;
    if (!canUndoChange()) return;
    commit();
    startJob(Job::changing, [this, source = s.source](std::stop_token, const auto&) -> std::function<void()> {
        const auto changed = source->undo_change();
        return [this, changed] {
            emit message(tr("Restored %1 games").arg(QLocale().toString(changed)));
            state_->copy({Step::Kind::undo, 0, 0, 0, {}, {}, 0});
            state_->copiedGames.clear();
            if (!modified() && !state_->source->can_undo_change()) clearCopy();
            state_->games->updateAll();
            if (state_->game) loadGame(*state_->game);
            refreshValues();
        };
    });
}
