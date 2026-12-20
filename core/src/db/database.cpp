#include <chesscore/database.hpp>
#include <chesscore/game_catalog.hpp>
#include <chesscore/game_preview.hpp>
#include <chesscore/opening_tree.hpp>
#include <chesscore/game_table.hpp>

#include "catalog_builder.hpp"
#include "crosstable_builder.hpp"
#include "rating_builder.hpp"
#include "game_record.hpp"
#include "game/board_position.hpp"
#include "game/game_columns.hpp"
#include "player_names.hpp"
#include "pgn/pgn.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <charconv>
#include <concepts>
#include <deque>
#include <exception>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace chesscore {
namespace {

using namespace detail;
namespace fs = std::filesystem;

constexpr std::string_view magic = "OCDBP2\r\n";
constexpr std::uint32_t format_version = 1;
constexpr std::uint64_t index_record_size = 16;

template<std::unsigned_integral Integer>
void append_integer(std::string& bytes, Integer value)
{
    std::array<char, sizeof(Integer)> encoded;
    for (std::size_t i = 0; i < sizeof(Integer); ++i) {
        encoded[i] = static_cast<char>((static_cast<std::uint64_t>(value) >> (8 * i)) & 0xff);
    }
    bytes.append(encoded.data(), encoded.size());
}

unsigned worker_count() noexcept
{
    return std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
}

// Runs batch jobs on worker threads and consumes their results in submission order.
// Request a stop before destroying it while jobs are pending: the destructor waits for them.
template<typename Result>
class OrderedJobs {
public:
    explicit OrderedJobs(std::function<void(Result&&)> consume) : consume_(std::move(consume)) {}

    template<typename Job>
    void submit(Job&& job)
    {
        pending_.push_back(std::async(std::launch::async, std::forward<Job>(job)));
        if (pending_.size() >= limit_) {
            consume_oldest();
        }
    }

    void finish()
    {
        while (!pending_.empty()) {
            consume_oldest();
        }
    }

private:
    void consume_oldest()
    {
        auto result = pending_.front().get();
        pending_.pop_front();
        consume_(std::move(result));
    }

    std::function<void(Result&&)> consume_;
    std::deque<std::future<Result>> pending_;
    std::size_t limit_ = worker_count();
};

void append_string(std::string& bytes, std::string_view value)
{
    if (value.size() > max_game_bytes || bytes.size() + value.size() > max_game_bytes) {
        throw std::runtime_error("binary game exceeds the byte limit");
    }
    append_integer(bytes, static_cast<std::uint32_t>(value.size()));
    bytes.append(value);
}

class Bytes {
public:
    explicit Bytes(std::string_view data) : data_(data) {}

    [[nodiscard]] std::string_view read(std::size_t length)
    {
        if (length > data_.size()) {
            throw std::runtime_error("truncated binary record");
        }
        const auto prefix = data_.substr(0, length);
        data_.remove_prefix(length);
        return prefix;
    }

    template<std::unsigned_integral Integer>
    [[nodiscard]] Integer integer()
    {
        const auto bytes = read(sizeof(Integer));
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            value |= static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[i])) << (8 * i);
        }
        return static_cast<Integer>(value);
    }

    [[nodiscard]] std::string text() { return std::string(read(integer<std::uint32_t>())); }
    [[nodiscard]] bool empty() const noexcept { return data_.empty(); }
    [[nodiscard]] std::string_view remaining() const noexcept { return data_; }

private:
    std::string_view data_;
};

void encode(const Game& game, std::string& body)
{
    body.clear();
    append_integer(body, static_cast<std::uint32_t>(game.tags.size()));
    append_integer(body, static_cast<std::uint8_t>(game.result));
    append_integer(body, game.result_index);
    for (const auto& [name, value] : game.tags) {
        append_string(body, name);
        append_string(body, value);
    }
    for (const auto& event : game.events) {
        if (event.kind == EventKind::move) {
            append_integer(body, event.value);
        } else {
            append_integer(body, static_cast<std::uint8_t>(event.kind));
            if (event.kind == EventKind::nag) {
                append_integer(body, event.value);
            } else if (event.kind == EventKind::comment || event.kind == EventKind::line_comment) {
                append_string(body, event.text);
            }
        }
    }
    if (body.size() > max_game_bytes) {
        throw std::runtime_error("binary game exceeds the byte limit");
    }
}

Game read_game_header(Bytes& bytes)
{
    const auto tag_count = bytes.integer<std::uint32_t>();
    const auto result = bytes.integer<std::uint8_t>();
    if (result > static_cast<std::uint8_t>(Result::draw) || tag_count > max_game_events) {
        throw std::runtime_error("invalid binary game header");
    }
    Game game;
    game.result = static_cast<Result>(result);
    game.result_index = bytes.integer<std::uint32_t>();
    for (std::uint32_t i = 0; i < tag_count; ++i) {
        auto name = bytes.text();
        game.tags.emplace_back(std::move(name), bytes.text());
    }
    return game;
}

struct EventView {
    EventKind kind;
    std::uint16_t value = 0;
    std::string_view text{};
};

EventView read_game_event(Bytes& bytes)
{
    const auto code = bytes.integer<std::uint8_t>();
    if ((code & 1) == 0) {
        const auto high = bytes.integer<std::uint8_t>();
        return {EventKind::move, static_cast<std::uint16_t>(code | (high << 8))};
    }
    const auto kind = static_cast<EventKind>(code);
    switch (kind) {
    case EventKind::comment:
    case EventKind::line_comment: return {kind, 0, bytes.read(bytes.integer<std::uint32_t>())};
    case EventKind::nag: return {kind, bytes.integer<std::uint16_t>()};
    case EventKind::branch:
    case EventKind::end_branch: return {kind};
    default: throw std::runtime_error("unknown binary game event");
    }
}

Game decode(std::string_view body, bool headers_only = false)
{
    Bytes bytes(body);
    auto game = read_game_header(bytes);
    if (headers_only) {
        return game;
    }
    // Moves take two bytes, so this covers typical games without regrowth.
    game.events.reserve(std::min(body.size() / 2, static_cast<std::size_t>(max_game_events)));
    while (!bytes.empty()) {
        if (game.events.size() == max_game_events) {
            throw std::runtime_error("binary game exceeds the event limit");
        }
        const auto event = read_game_event(bytes);
        game.events.push_back({event.kind, event.value, std::string(event.text)});
    }
    if (game.result_index > game.events.size()) {
        throw std::runtime_error("invalid binary result position");
    }
    for (std::size_t i = game.result_index; i < game.events.size(); ++i) {
        if (game.events[i].kind != EventKind::comment && game.events[i].kind != EventKind::line_comment) {
            throw std::runtime_error("non-comment event after binary game result");
        }
    }
    return game;
}

std::ofstream create_file(const fs::path& path)
{
    std::ofstream file(path, std::ios::binary | std::ios::noreplace);
    if (!file) {
        throw std::runtime_error("cannot create " + path.filename().string());
    }
    file.exceptions(std::ios::failbit | std::ios::badbit);
    return file;
}

std::ifstream open_file(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("cannot open " + path.filename().string());
    }
    return file;
}

void write(std::ostream& file, std::string_view bytes)
{
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void read(std::istream& file, char* bytes, std::size_t length)
{
    if (!file.read(bytes, static_cast<std::streamsize>(length))) {
        throw std::runtime_error("truncated database file or read error");
    }
}

// Flushes a closed file, so that renaming it over its target never publishes unwritten data.
void flush_file(const fs::path& path)
{
#ifdef _WIN32
    const auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open the staged file for flush");
    const bool flushed = FlushFileBuffers(handle);
    CloseHandle(handle);
#else
    const int handle = open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (handle < 0) throw std::runtime_error("cannot open the staged file for flush");
    const bool flushed = fsync(handle) == 0;
    close(handle);
#endif
    if (!flushed) throw std::runtime_error("cannot flush the staged file");
}

class EditedGames {
public:
    explicit EditedGames(const fs::path& directory) : path_(directory / "edits")
    {
        std::error_code error;
        fs::directory_iterator files(path_, error);
        if (error == std::errc::no_such_file_or_directory) return;
        if (error) throw fs::filesystem_error("cannot list edited games", path_, error);
        for (const auto& file : files) {
            if (file.path().extension() != ".bin") continue;
            const auto name = file.path().stem().string();
            std::uint64_t ordinal = 0;
            const auto [end, parse_error] = std::from_chars(name.data(), name.data() + name.size(), ordinal);
            if (parse_error == std::errc{} && end == name.data() + name.size() && name == std::to_string(ordinal)) {
                ordinals_.insert(ordinal);
            }
        }
    }

    [[nodiscard]] bool contains(std::uint64_t ordinal) const
    {
        return !ordinals_.empty() && ordinals_.contains(ordinal);
    }

    bool read_if_edited(std::uint64_t ordinal, std::string& body) const
    {
        if (!contains(ordinal)) return false;
        if (!read_record(path_, ordinal, body)) throw std::runtime_error("an edited game disappeared during the read");
        return true;
    }

    static bool read_record(const fs::path& edits, std::uint64_t ordinal, std::string& body)
    {
        const auto file = edits / (std::to_string(ordinal) + ".bin");
#ifdef _WIN32
        // An open reader keeps the previous immutable record alive during atomic replacement.
        const auto handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return false;
            throw fs::filesystem_error("cannot open the edited game", file,
                std::error_code(static_cast<int>(error), std::system_category()));
        }
        std::unique_ptr<void, decltype(&CloseHandle)> guard(handle, CloseHandle);
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(handle, &size) || size.QuadPart <= 0 || size.QuadPart > max_game_bytes) {
            throw std::runtime_error("invalid edited game length");
        }
        body.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read_size = 0;
        if (!ReadFile(handle, body.data(), static_cast<DWORD>(body.size()), &read_size, nullptr) || read_size != body.size()) {
            throw std::runtime_error("cannot read the edited game");
        }
#else
        if (!fs::exists(file)) return false;
        auto stream = open_file(file);
        stream.seekg(0, std::ios::end);
        const auto size = stream.tellg();
        if (size <= 0 || size > static_cast<std::streamoff>(max_game_bytes)) throw std::runtime_error("invalid edited game length");
        body.resize(static_cast<std::size_t>(size));
        stream.seekg(0);
        read(stream, body.data(), body.size());
#endif
        return true;
    }

private:
    fs::path path_;
    std::unordered_set<std::uint64_t> ordinals_;
};

class FileLock {
public:
    explicit FileLock(const fs::path& path)
    {
#ifdef _WIN32
        handle_ = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot lock " + path.filename().string() + ". Another save may be running");
#else
        handle_ = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
        if (handle_ < 0) throw std::runtime_error("cannot open " + path.filename().string());
        if (flock(handle_, LOCK_EX | LOCK_NB) != 0) {
            close(handle_);
            throw std::runtime_error("cannot lock " + path.filename().string() + ". Another save may be running");
        }
#endif
    }

    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    ~FileLock()
    {
#ifdef _WIN32
        CloseHandle(handle_);
#else
        close(handle_);
#endif
    }

private:
#ifdef _WIN32
    HANDLE handle_;
#else
    int handle_;
#endif
};

class StagedDatabase {
public:
    explicit StagedDatabase(fs::path destination)
        : destination_(std::move(destination)), staging_(destination_)
    {
        if (fs::exists(destination_)) {
            throw std::runtime_error("destination already exists");
        }
        staging_ += ".importing";
        if (!fs::create_directory(staging_)) {
            throw std::runtime_error("an import is active or an interrupted import left a .importing folder");
        }
    }

    StagedDatabase(const StagedDatabase&) = delete;
    StagedDatabase& operator=(const StagedDatabase&) = delete;

    ~StagedDatabase()
    {
        if (!published_) {
            std::error_code cleanup_error;
            fs::remove_all(staging_, cleanup_error);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return staging_; }

    void publish()
    {
        if (fs::exists(destination_)) {
            throw std::runtime_error("destination already exists");
        }
        fs::rename(staging_, destination_);
        published_ = true;
    }

private:
    fs::path destination_;
    fs::path staging_;
    bool published_ = false;
};

class DatabaseWriter {
public:
    explicit DatabaseWriter(const fs::path& destination)
        : directory_(destination), index_(create_file(directory_.path() / "games.idx")),
          moves_(create_file(directory_.path() / "moves.dat")) {}

    void append(std::string_view bodies, std::span<const std::uint64_t> sizes)
    {
        entries_.clear();
        entries_.reserve(sizes.size() * index_record_size);
        for (const auto length : sizes) {
            append_integer(entries_, offset_);
            append_integer(entries_, length);
            offset_ += length;
        }
        write(index_, entries_);
        write(moves_, bodies);
        count_ += sizes.size();
    }

    std::uint64_t finish()
    {
        moves_.close();
        index_.close();
        std::string header(magic);
        append_integer(header, format_version);
        append_integer(header, count_);
        append_integer(header, offset_);
        auto header_file = create_file(directory_.path() / "header.bin");
        write(header_file, header);
        header_file.close();
        directory_.publish();
        return count_;
    }

    [[nodiscard]] std::uint64_t count() const noexcept { return count_; }

private:
    StagedDatabase directory_;
    std::ofstream index_;
    std::ofstream moves_;
    std::string entries_;
    std::uint64_t count_ = 0;
    std::uint64_t offset_ = 0;
};

class DatabaseReader {
public:
    explicit DatabaseReader(const fs::path& directory, bool read_edits = true)
        : index_(open_file(directory / "games.idx")), moves_(open_file(directory / "moves.dat"))
    {
        auto header = open_file(directory / "header.bin");
        std::array<char, magic.size() + sizeof(format_version) + 2 * sizeof(std::uint64_t)> header_bytes;
        read(header, header_bytes.data(), header_bytes.size());
        Bytes fields(std::string_view(header_bytes.data(), header_bytes.size()));
        if (fields.read(magic.size()) != magic || fields.integer<std::uint32_t>() != format_version) {
            throw std::runtime_error("unsupported OCDB prototype format");
        }
        count_ = fields.integer<std::uint64_t>();
        moves_size_ = fields.integer<std::uint64_t>();
        const auto index_size = fs::file_size(directory / "games.idx");
        if (index_size % index_record_size != 0 || index_size / index_record_size != count_ ||
            moves_size_ != fs::file_size(directory / "moves.dat")) {
            throw std::runtime_error("database files disagree with the header");
        }
        if (read_edits) edits_.emplace(directory);
    }

    [[nodiscard]] std::uint64_t count() const noexcept { return count_; }

    void seek(std::uint64_t game)
    {
        if (game >= count_) {
            throw std::runtime_error("game is outside the database");
        }
        index_.seekg(static_cast<std::streamoff>(game * index_record_size));
        const auto [offset, length] = next_entry();
        (void)length;
        index_.seekg(static_cast<std::streamoff>(game * index_record_size));
        moves_.seekg(static_cast<std::streamoff>(offset));
        offset_ = offset;
        ordinal_ = game;
    }

    void next(std::string& body)
    {
        const auto [offset, length] = next_entry();
        if (offset != offset_) {
            throw std::runtime_error("noncontiguous game body offset");
        }
        body.resize(static_cast<std::size_t>(length));
        read(moves_, body.data(), body.size());
        offset_ += length;
        if (edits_) edits_->read_if_edited(ordinal_, body);
        ++ordinal_;
    }

    void finish() const
    {
        if (offset_ != moves_size_) {
            throw std::runtime_error("unindexed bytes in moves.dat");
        }
    }

private:
    std::pair<std::uint64_t, std::uint64_t> next_entry()
    {
        std::array<char, index_record_size> entry;
        read(index_, entry.data(), entry.size());
        Bytes fields(std::string_view(entry.data(), entry.size()));
        const auto offset = fields.integer<std::uint64_t>();
        const auto length = fields.integer<std::uint64_t>();
        if (offset > moves_size_ || length == 0 || length > max_game_bytes || length > moves_size_ - offset) {
            throw std::runtime_error("invalid game body offset or length");
        }
        return {offset, length};
    }

    std::ifstream index_;
    std::ifstream moves_;
    std::uint64_t count_ = 0;
    std::uint64_t moves_size_ = 0;
    std::uint64_t offset_ = 0;
    std::uint64_t ordinal_ = 0;
    std::optional<EditedGames> edits_;
};

struct Batch {
    std::string bodies;
    std::vector<std::uint64_t> sizes;
    std::uint64_t bytes_read = 0;
    // Set when a game failed. The bodies then hold only the games before it.
    std::string error;
    bool replay_error = false;
    bool truncated = false;
    // The chunk's text, returned for reuse.
    std::string buffer;
};

template<typename Transform>
void append_database(DatabaseReader& input, DatabaseWriter& output, std::stop_token stop, Transform transform)
{
    std::string body;
    Batch batch;
    for (std::uint64_t game = 0; game < input.count(); ++game) {
        if (stop.stop_requested()) throw std::runtime_error("database copy cancelled");
        input.next(body);
        const auto next = transform(std::string_view(body));
        batch.bodies.append(next);
        batch.sizes.push_back(next.size());
        if (batch.bodies.size() >= 2 * 1024 * 1024) {
            output.append(batch.bodies, batch.sizes);
            batch.bodies.clear();
            batch.sizes.clear();
        }
    }
    input.finish();
    output.append(batch.bodies, batch.sizes);
}

std::string_view replace_player_tags(std::string_view body, const NameRules& names, std::string& rewritten,
    std::uint64_t& replacements)
{
    Bytes bytes(body);
    const auto count = bytes.integer<std::uint32_t>();
    if (count > max_game_events) throw std::runtime_error("invalid binary game header");
    constexpr std::size_t result_header = sizeof(std::uint8_t) + sizeof(std::uint32_t);
    (void)bytes.read(result_header);
    rewritten.clear();
    std::size_t copied = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto tag = bytes.read(bytes.integer<std::uint32_t>());
        const auto start = body.size() - bytes.remaining().size();
        const auto value = bytes.read(bytes.integer<std::uint32_t>());
        if (tag != "White" && tag != "Black") continue;
        const auto known = names.find(value);
        if (known == names.end() || known->second == value) continue;
        rewritten.append(body.substr(copied, start - copied));
        append_string(rewritten, known->second);
        copied = body.size() - bytes.remaining().size();
        ++replacements;
    }
    if (copied == 0) return body;
    rewritten.append(body.substr(copied));
    if (rewritten.size() > max_game_bytes) throw std::runtime_error("binary game exceeds the byte limit");
    return rewritten;
}

// Parses, replays, and encodes one chunk of whole PGN games.
Batch parse_batch(PgnChunker::Chunk chunk, PgnEncoding encoding, std::stop_token stop)
{
    Batch batch;
    batch.bytes_read = chunk.end_offset;
    batch.truncated = chunk.truncated;
    std::string body;
    try {
        PgnReader reader(chunk.text, encoding, chunk.start_of_input, chunk.start_of_line);
        while (true) {
            if (stop.stop_requested()) {
                throw std::runtime_error("import cancelled");
            }
            auto game = reader.next();
            if (!game) {
                break;
            }
            batch.replay_error = true;
            resolve_moves(*game);
            encode(*game, body);
            batch.replay_error = false;
            batch.bodies.append(body);
            batch.sizes.push_back(body.size());
        }
    } catch (const std::exception& error) {
        batch.error = error.what();
    }
    batch.buffer = std::move(chunk.text);
    return batch;
}

struct PgnText {
    std::string text;
    std::uint64_t games = 0;
    // Set when a game failed. The text then holds only the complete games before it.
    std::string error;
};

PgnText format_batch(const Batch& batch, std::stop_token stop)
{
    PgnText pgn;
    pgn.text.reserve(batch.bodies.size() * 4);
    std::string_view bodies(batch.bodies);
    for (const auto size : batch.sizes) {
        const auto complete = pgn.text.size();
        try {
            if (stop.stop_requested()) {
                throw std::runtime_error("export cancelled");
            }
            write_pgn(pgn.text, decode(bodies.substr(0, static_cast<std::size_t>(size))));
        } catch (const std::exception& error) {
            pgn.text.resize(complete);
            pgn.error = error.what();
            break;
        }
        bodies.remove_prefix(static_cast<std::size_t>(size));
        ++pgn.games;
    }
    return pgn;
}

#ifdef _WIN32
class ReadMapping {
public:
    explicit ReadMapping(const fs::path& file)
    {
        const auto path = fs::absolute(file);
        file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) {
            throw std::runtime_error("could not open the database for mapping");
        }
        LARGE_INTEGER length{};
        if (!GetFileSizeEx(file_, &length) || length.QuadPart <= 0 ||
            static_cast<std::uint64_t>(length.QuadPart) > std::numeric_limits<std::size_t>::max()) {
            close();
            throw std::runtime_error("invalid database file mapping size");
        }
        size_ = static_cast<std::size_t>(length.QuadPart);
        mapping_ = CreateFileMappingW(file_, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (mapping_) {
            data_ = static_cast<const char*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, 0));
        }
        if (!data_) {
            close();
            throw std::runtime_error("could not map the database file");
        }
    }

    ~ReadMapping() { close(); }
    ReadMapping(const ReadMapping&) = delete;
    ReadMapping& operator=(const ReadMapping&) = delete;

    std::string_view at(std::uint64_t offset, std::uint64_t length) const
    {
        if (offset > size_ || length > size_ - offset) {
            throw std::runtime_error("mapped database record is out of range");
        }
        return {data_ + static_cast<std::size_t>(offset), static_cast<std::size_t>(length)};
    }

private:
    void close() noexcept
    {
        if (data_) UnmapViewOfFile(data_);
        if (mapping_) CloseHandle(mapping_);
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    }

    HANDLE file_ = INVALID_HANDLE_VALUE;
    HANDLE mapping_ = nullptr;
    const char* data_ = nullptr;
    std::size_t size_ = 0;
};

class TableReader {
public:
    explicit TableReader(const GameSource& source)
        : count_(DatabaseReader(source.path, false).count()), index_(source.path / "games.idx"), moves_(source.path / "moves.dat"),
          edits_(source.path)
    {
        if (count_ != source.games) {
            throw std::runtime_error("database changed since it was opened");
        }
    }

    [[nodiscard]] bool edited(std::uint64_t game) const { return edits_.contains(game); }

    // The current record, or the base record when an edit should be ignored.
    std::string_view body(std::uint64_t game, bool use_edits = true)
    {
        if (game >= count_) {
            throw std::runtime_error("game is outside the database");
        }
        Bytes fields(index_.at(game * index_record_size, index_record_size));
        const auto offset = fields.integer<std::uint64_t>();
        const auto length = fields.integer<std::uint64_t>();
        if (length == 0 || length > max_game_bytes) {
            throw std::runtime_error("invalid game record length");
        }
        if (use_edits && edits_.read_if_edited(game, edited_body_)) return edited_body_;
        return moves_.at(offset, length);
    }

private:
    std::uint64_t count_;
    ReadMapping index_;
    ReadMapping moves_;
    EditedGames edits_;
    std::string edited_body_;
};
#else
class TableReader {
public:
    explicit TableReader(const GameSource& source) : input_(source.path, false), edits_(source.path)
    {
        if (input_.count() != source.games) {
            throw std::runtime_error("database changed since it was opened");
        }
    }

    [[nodiscard]] bool edited(std::uint64_t game) const { return edits_.contains(game); }

    std::string_view body(std::uint64_t game, bool use_edits = true)
    {
        if (use_edits && edits_.read_if_edited(game, body_)) return body_;
        if (game != next_) {
            input_.seek(game);
        }
        input_.next(body_);
        next_ = game + 1;
        return body_;
    }

private:
    DatabaseReader input_;
    EditedGames edits_;
    std::string body_;
    std::uint64_t next_ = 0;
};
#endif

std::vector<std::uint64_t> source_offsets(std::span<const GameSource> sources)
{
    std::vector<std::uint64_t> offsets{0};
    for (const auto& source : sources) {
        if (source.games > std::numeric_limits<std::uint32_t>::max() - offsets.back()) {
            throw std::runtime_error("too many games for one database view");
        }
        offsets.push_back(offsets.back() + source.games);
    }
    return offsets;
}

bool digit(char c) { return c >= '0' && c <= '9'; }

unsigned folded(char c)
{
    return static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
}

std::string_view digit_run(std::string_view& text)
{
    const auto end = std::ranges::find_if_not(text, digit);
    const auto length = static_cast<std::size_t>(end - text.begin());
    const auto number = text.substr(0, length);
    text.remove_prefix(length);
    const auto first = number.find_first_not_of('0');
    return first == std::string_view::npos ? std::string_view{} : number.substr(first);
}

bool natural_less(std::string_view left, std::string_view right)
{
    while (!left.empty() && !right.empty()) {
        if (digit(left.front()) && digit(right.front())) {
            const auto a = digit_run(left);
            const auto b = digit_run(right);
            if (a.size() != b.size()) return a.size() < b.size();
            if (a != b) return a < b;
        } else {
            const auto a = folded(left.front());
            const auto b = folded(right.front());
            if (a != b) return a < b;
            left.remove_prefix(1);
            right.remove_prefix(1);
        }
    }
    return left.empty() && !right.empty();
}

#ifdef _WIN32
std::vector<std::string> windows_sort_keys(std::span<const std::string_view> values, std::stop_token stop)
{
    std::vector<std::string> keys(values.size());
    std::wstring wide;
    std::wstring key;
    constexpr DWORD flags = LCMAP_SORTKEY | NORM_IGNORECASE | SORT_DIGITSASNUMBERS;
    for (std::size_t i = 1; i < values.size(); ++i) {
        if ((i & 32767) == 0 && stop.stop_requested()) throw std::runtime_error("sort cancelled");
        const auto value = values[i];
        wide.resize(value.size());
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            wide.data(), static_cast<int>(wide.size()));
        if (!length) return {};
        const int bytes = LCMapStringEx(LOCALE_NAME_INVARIANT, flags, wide.data(), length, nullptr, 0, nullptr, nullptr, 0);
        if (!bytes) return {};
        key.resize((static_cast<std::size_t>(bytes) + sizeof(wchar_t) - 1) / sizeof(wchar_t));
        if (!LCMapStringEx(LOCALE_NAME_INVARIANT, flags, wide.data(), length, key.data(), bytes, nullptr, nullptr, 0)) {
            return {};
        }
        keys[i].assign(reinterpret_cast<const char*>(key.data()), static_cast<std::size_t>(bytes));
    }
    return keys;
}
#endif

struct TextHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view value) const noexcept { return std::hash<std::string_view>{}(value); }
};

// One worker's share of a sort scan. Its keys hold slice-local text IDs until the merge, and 0 means missing.
struct SortSlice {
    std::unordered_map<std::string, std::uint32_t, TextHash, std::equal_to<>> ids;
    std::vector<const std::string*> text{nullptr};
};

std::size_t scan_count(std::uint64_t total)
{
    return total == 0 ? 0 : static_cast<std::size_t>(std::clamp<std::uint64_t>(total / 65536, 1, worker_count()));
}

template<typename Scan>
void parallel_scan(std::uint64_t total, std::size_t slices, std::stop_token stop, const SortObserver& observer, Scan scan)
{
    std::atomic<std::uint64_t> scanned{0};
    std::stop_source internal_stop;
    std::stop_callback forward_stop(stop, [&internal_stop] { internal_stop.request_stop(); });
    std::vector<std::future<void>> jobs;
    jobs.reserve(slices);
    try {
        for (std::size_t i = 0; i < slices; ++i) {
            jobs.push_back(std::async(std::launch::async, [&, i, work_stop = internal_stop.get_token()] {
                scan(i, total * i / slices, total * (i + 1) / slices, scanned, work_stop);
            }));
        }
        // Collect slices as they finish so that one failure stops the rest early.
        for (auto remaining = jobs.size(); remaining != 0;) {
            for (auto& job : jobs) {
                if (job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                    job.get();
                    --remaining;
                }
            }
            if (remaining != 0) {
                if (observer) observer(scanned.load(), total);
                std::ranges::find_if(jobs, &std::future<void>::valid)->wait_for(std::chrono::milliseconds(100));
            }
        }
    } catch (...) {
        internal_stop.request_stop();
        throw;
    }
}

template<typename Selection, typename Visit, typename Include = std::nullptr_t>
void scan_rows(std::span<const GameSource> sources, std::span<const std::uint64_t> offsets,
    std::uint64_t first, std::uint64_t last, Selection selection,
    std::atomic<std::uint64_t>& scanned, std::stop_token stop, Visit visit, Include include = nullptr)
{
    constexpr bool selected = !std::is_same_v<Selection, std::nullptr_t>;
    const auto ordinal = [selection](std::uint64_t row) -> std::uint64_t {
        if constexpr (selected) return (*selection)[row];
        else return row;
    };
    auto reported = first;
    for (auto row = first; row < last;) {
        if (stop.stop_requested()) throw std::runtime_error("scan cancelled");
        const auto first_game = ordinal(row);
        if (first_game >= offsets.back()) throw std::runtime_error("game selection is out of range");
        const auto source = static_cast<std::size_t>(std::ranges::upper_bound(offsets, first_game) - offsets.begin() - 1);
        const auto begin = offsets[source];
        const auto end = offsets[source + 1];
        const auto last_row = selected ? last : std::min(last, end);
        TableReader input(sources[source]);
        for (; row < last_row; ++row) {
            const auto game = ordinal(row);
            if constexpr (selected) {
                if (game < begin || game >= end) break;
            }
            constexpr auto interval = std::is_same_v<Include, std::nullptr_t> ? 32767 : 511;
            if (((row - first) & interval) == 0) {
                if (stop.stop_requested()) throw std::runtime_error("scan cancelled");
                scanned += row - reported;
                reported = row;
            }
            if constexpr (!std::is_same_v<Include, std::nullptr_t>) {
                if (!input.edited(game - begin) && !include(source, game - begin)) continue;
            }
            visit(row, input.body(game - begin));
        }
    }
    scanned += last - reported;
}

class TextFilter {
public:
    explicit TextFilter(std::string_view needle) : needle_(needle)
    {
#ifdef _WIN32
        const auto non_ascii = [](char c) { return static_cast<unsigned char>(c) >= 128; };
        unicode_ = std::ranges::any_of(needle, non_ascii);
        to_wide(needle, wide_needle_);
#endif
    }

    bool matches(std::string_view text)
    {
        if (needle_.empty()) return true;
        if (std::search(text.begin(), text.end(), needle_.begin(), needle_.end(),
            [](char a, char b) { return folded(a) == folded(b); }) != text.end()) return true;
#ifdef _WIN32
        const auto non_ascii = [](char c) { return static_cast<unsigned char>(c) >= 128; };
        if (!wide_needle_.empty() && (unicode_ || std::ranges::any_of(text, non_ascii)) && to_wide(text, wide_text_)) {
            return FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE, wide_text_.data(),
                static_cast<int>(wide_text_.size()), wide_needle_.data(), static_cast<int>(wide_needle_.size()),
                nullptr, nullptr, nullptr, 0) >= 0;
        }
#endif
        return false;
    }

private:
    std::string_view needle_;
#ifdef _WIN32
    static bool to_wide(std::string_view text, std::wstring& wide)
    {
        if (text.empty() || text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return false;
        wide.resize(text.size());
        const auto length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
            wide.data(), static_cast<int>(wide.size()));
        wide.resize(static_cast<std::size_t>(length));
        return length != 0;
    }

    bool unicode_ = false;
    std::wstring wide_needle_;
    std::wstring wide_text_;
#endif
};

bool matches_year(std::string_view date, std::string_view year)
{
    return date.starts_with(year) && (date.size() == year.size() || date[year.size()] == '.');
}

}

PreviewPosition detail::preview_position(const chess::Board& board)
{
    PreviewPosition position{};
    for (std::size_t square = 0; square < position.pieces.size(); ++square) {
        const auto piece = board.at(chess::Square(static_cast<int>(square)));
        position.pieces[square] = static_cast<std::string_view>(piece).front();
    }
    position.white_to_move = board.sideToMove() == chess::Color::WHITE;
    position.fen = board.getFen();
    return position;
}

PreviewPosition detail::advance_preview(Replay& replay, chess::Move move)
{
    const auto& board = replay.board();
    const auto side = board.sideToMove();
    const auto number = board.fullMoveNumber();
    const bool null = move == chess::Move::NULL_MOVE;
    auto san = null ? std::string("Z0") : chess::uci::moveToSan(board, move);
    auto uci = null ? std::string("0000") : chess::uci::moveToUci(move, board.chess960());
    replay.apply(move);
    auto position = preview_position(board);
    position.san = std::move(san);
    position.uci = std::move(uci);
    position.move_number = number;
    if (!null) {
        position.from = move.from().index();
        position.to = move.typeOf() == chess::Move::CASTLING ? board.kingSq(side).index() : move.to().index();
    }
    return position;
}

std::uint32_t GameOrder::ordinal(std::size_t position, bool descending) const
{
    if (!descending || groups.empty() || position >= groups.back()) {
        return rows.at(position);
    }
    const auto present = groups.back();
    const auto end = std::ranges::upper_bound(groups, present - 1 - position);
    const auto start = *(end - 1);
    return rows.at(start + (position - (present - *end)));
}

std::expected<GameSource, std::string> open_game_source(const fs::path& directory)
{
    try {
        return GameSource{directory, DatabaseReader(directory, false).count()};
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<GamePreview, std::string> read_game_preview(const GameSource& source, std::uint64_t ordinal, std::stop_token stop)
{
    try {
        if (stop.stop_requested()) throw std::runtime_error("preview cancelled");
        if (ordinal >= source.games) throw std::runtime_error("game is outside the database");
        TableReader input(source);
        Bytes bytes(input.body(ordinal));
        const auto game = read_game_header(bytes);
        if (game.result_index > max_game_events) throw std::runtime_error("invalid binary result position");

        GamePreview preview;
        preview.chess960 = is_chess960(normalized_variant(tag(game.tags, "Variant")));
        preview.headers = {std::string(tag(game.tags, "White")), std::string(tag(game.tags, "Black")),
            std::string(result_text(game.result)), std::string(tag(game.tags, "Event")), std::string(tag(game.tags, "Date"))};
        Replay replay(game.tags);
        preview.positions.reserve(std::min<std::size_t>(game.result_index, preview_plies) + 1);
        preview.positions.push_back(preview_position(replay.board()));
        std::size_t depth = 0;
        for (std::uint32_t i = 0; i < game.result_index; ++i) {
            if ((i & 255) == 0 && stop.stop_requested()) throw std::runtime_error("preview cancelled");
            const auto event = read_game_event(bytes);
            if (event.kind == EventKind::branch) {
                if (++depth > max_variation_depth) throw std::runtime_error("variation exceeds the nesting limit");
            } else if (event.kind == EventKind::end_branch) {
                if (depth == 0) throw std::runtime_error("unmatched variation");
                --depth;
            } else if (event.kind == EventKind::move && depth == 0) {
                if (preview.positions.size() > preview_plies) {
                    preview.truncated = true;
                    break;
                }
                const auto move = replay.decode_move(event.value);
                if (!replay.legal(move)) throw std::runtime_error("illegal move in binary game");
                preview.positions.push_back(advance_preview(replay, move));
            }
        }
        if (depth != 0) throw std::runtime_error("unmatched variation");
        return preview;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<EncodedBoardMove, BoardMoveError> detail::board_move(std::string_view fen, bool chess960, int from, int to, char promotion)
{
    if (from < 0 || from >= 64 || to < 0 || to >= 64 || fen.empty()) return std::unexpected(BoardMoveError::illegal);
    try {
        Replay replay({{"FEN", std::string(fen)}, {"Variant", chess960 ? "Chess960" : "Standard"}});
        chess::Movelist moves;
        chess::movegen::legalmoves(moves, replay.board());
        const auto played = [&replay](chess::Move move) {
            return EncodedBoardMove{encode_move(move), advance_preview(replay, move)};
        };
        std::optional<chess::Move> castle;
        for (const auto move : moves) {
            if (move.from().index() != from) continue;
            if (move.typeOf() == chess::Move::CASTLING) {
                const int king = (from / 8) * 8 + (move.to().index() > from ? 6 : 2);
                if (move.to().index() == to) return played(move);
                if (king == to && from != to) castle = move;
                continue;
            }
            if (move.to().index() != to) continue;
            if (move.typeOf() == chess::Move::PROMOTION) {
                if (promotion == '\0') return std::unexpected(BoardMoveError::promotion_required);
                constexpr std::string_view types = "pnbrqk";
                if (types[static_cast<std::size_t>(static_cast<int>(move.promotionType()))] != promotion) continue;
            }
            return played(move);
        }
        if (castle) return played(*castle);
    } catch (const std::exception&) {
        // The GUI uses positions produced by the core. Treat an unusable position as an illegal drop.
    }
    return std::unexpected(BoardMoveError::illegal);
}

std::expected<PreviewPosition, BoardMoveError> play_board_move(std::string_view fen, bool chess960, int from, int to, char promotion)
{
    auto move = board_move(fen, chess960, from, to, promotion);
    if (!move) return std::unexpected(move.error());
    return std::move(move->position);
}

std::string detail::read_game_record(const GameSource& source, std::uint64_t ordinal)
{
    DatabaseReader reader(source.path, false);
    if (reader.count() != source.games) throw std::runtime_error("database changed since it was opened");
    if (ordinal >= reader.count()) throw std::runtime_error("game is outside the database");
    std::string body;
    if (!EditedGames::read_record(source.path / "edits", ordinal, body)) {
        reader.seek(ordinal);
        reader.next(body);
    }
    return body;
}

Game detail::decode_game_record(std::string_view body) { return decode(body); }

std::string detail::encode_game_record(const Game& game)
{
    std::string body;
    encode(game, body);
    return body;
}

void detail::replace_game_record(const GameSource& source, std::uint64_t ordinal, std::string_view original,
    std::string_view replacement, std::stop_token stop)
{
    if (stop.stop_requested()) throw std::runtime_error("game save cancelled");
    const auto directory = source.path / "edits";
    fs::create_directory(directory);
    const auto key = std::to_string(ordinal);
    const FileLock lock(directory / (key + ".lock"));
    if (read_game_record(source, ordinal) != original) {
        throw std::runtime_error("this game changed on disk since it was opened");
    }
    if (replacement == original) return;

    const auto staging = directory / (key + ".pending");
    const auto target = directory / (key + ".bin");
    try {
        fs::remove(staging); // Recover a save interrupted before publication.
        auto output = create_file(staging);
        write(output, replacement);
        output.close();
        flush_file(staging);
#ifdef _WIN32
        for (int retry = 0; ; ++retry) {
            if (stop.stop_requested()) throw std::runtime_error("game save cancelled");
            if (MoveFileExW(staging.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) break;
            const auto error = GetLastError();
            if (retry == 5 || (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED)) {
                throw fs::filesystem_error("cannot publish the edited game", target,
                    std::error_code(static_cast<int>(error), std::system_category()));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
#else
        if (stop.stop_requested()) throw std::runtime_error("game save cancelled");
        fs::rename(staging, target);
#endif
    } catch (...) {
        std::error_code ignored;
        fs::remove(staging, ignored);
        throw;
    }
}

std::expected<GameCatalog, std::string> build_game_catalog(std::span<const GameSource> sources,
    std::stop_token stop, const SortObserver& observer)
{
    try {
        const auto offsets = source_offsets(sources);
        const auto total = offsets.back();
        std::vector<CatalogBuilder> slices(scan_count(total));
        parallel_scan(total, slices.size(), stop, observer,
            [&](std::size_t slice, std::uint64_t first, std::uint64_t last, auto& scanned, std::stop_token work_stop) {
                HeaderProjection projection;
                scan_rows(sources, offsets, first, last, nullptr, scanned, work_stop,
                    [&](std::uint64_t, std::string_view body) { slices[slice].add(projection.catalog_headers(body)); });
            });
        if (observer) observer(total, total);
        if (stop.stop_requested()) throw std::runtime_error("catalog cancelled");
        if (slices.empty()) return GameCatalog{};
        auto builder = std::move(slices.front());
        for (std::size_t i = 1; i < slices.size(); ++i) builder.merge(std::move(slices[i]), stop);
        return builder.finish(stop);
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<RatingPool, std::string> build_rating_pool(std::span<const GameSource> sources,
    const GameSelection* selection, std::uint32_t minimum_games, std::stop_token stop, const SortObserver& observer)
{
    try {
        const auto offsets = source_offsets(sources);
        const auto total = selection ? selection->size() : offsets.back();
        std::vector<RatingBuilder> slices(scan_count(total));
        parallel_scan(total, slices.size(), stop, observer,
            [&](std::size_t slice, std::uint64_t first, std::uint64_t last, auto& scanned, std::stop_token work_stop) {
                HeaderProjection projection;
                const auto visit = [&](std::uint64_t, std::string_view body) { slices[slice].add(projection.catalog_headers(body)); };
                if (selection) scan_rows(sources, offsets, first, last, selection, scanned, work_stop, visit);
                else scan_rows(sources, offsets, first, last, nullptr, scanned, work_stop, visit);
            });
        if (observer) observer(total, total);
        if (slices.empty()) return RatingPool{};
        auto builder = std::move(slices.front());
        for (std::size_t i = 1; i < slices.size(); ++i) builder.merge(std::move(slices[i]), stop);
        if (stop.stop_requested()) throw std::runtime_error("rating pool cancelled");
        return builder.finish(minimum_games, stop);
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<Crosstable, std::string> build_crosstable(std::span<const GameSource> sources, const GameSelection* selection,
    std::size_t maximum_players, std::stop_token stop, const SortObserver& observer)
{
    try {
        const auto offsets = source_offsets(sources);
        const auto total = selection ? selection->size() : offsets.back();
        std::vector<CrosstableBuilder> slices(scan_count(total), CrosstableBuilder(maximum_players));
        parallel_scan(total, slices.size(), stop, observer,
            [&](std::size_t slice, std::uint64_t first, std::uint64_t last, auto& scanned, std::stop_token work_stop) {
                HeaderProjection projection;
                const auto visit = [&](std::uint64_t row, std::string_view body) {
                    slices[slice].add(projection.catalog_headers(body), selection ? (*selection)[row] : static_cast<std::uint32_t>(row));
                };
                if (selection) scan_rows(sources, offsets, first, last, selection, scanned, work_stop, visit);
                else scan_rows(sources, offsets, first, last, nullptr, scanned, work_stop, visit);
            });
        if (slices.empty()) return Crosstable{};
        auto builder = std::move(slices.front());
        for (std::size_t i = 1; i < slices.size(); ++i) builder.merge(std::move(slices[i]));
        if (stop.stop_requested()) throw std::runtime_error("crosstable cancelled");
        return builder.finish();
    } catch (const TooManyPlayers&) {
        Crosstable table;
        table.too_many_players = true;
        return table;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::vector<std::size_t> find_catalog_rows(const GameCatalog& catalog, CatalogSection section, std::string_view query,
    std::stop_token stop)
{
    TextFilter text(query);
    std::vector<std::size_t> rows;
    const auto count = section == CatalogSection::players ? catalog.players.size() : catalog.tournaments.size();
    for (std::size_t row = 0; row < count; ++row) {
        if ((row & 4095) == 0 && stop.stop_requested()) return {};
        if (section == CatalogSection::players) {
            if (text.matches(catalog.players[row].name)) rows.push_back(row);
        } else {
            const auto& key = catalog.tournaments[row].key;
            if (text.matches(key.event) || text.matches(key.site)) rows.push_back(row);
        }
    }
    return rows;
}

namespace {

// Three bits in a 512-bit signature exclude most unrelated games. Collisions
// cost a replay, never a false match.
using Signature = std::array<std::uint64_t, 8>;

void mark_position(Signature& bits, std::uint64_t key)
{
    for (int i = 0; i < 3; ++i, key >>= 9) bits[(key >> 6) & 7] |= std::uint64_t{1} << (key & 63);
}

bool may_contain(const Signature& bits, std::uint64_t key)
{
    for (int i = 0; i < 3; ++i, key >>= 9) {
        if (!(bits[(key >> 6) & 7] & (std::uint64_t{1} << (key & 63)))) return false;
    }
    return true;
}

// Replays main lines for a scan. It keeps its board between games, so that a game from the standard
// starting position costs no allocation or FEN parsing.
class MainLineWalker {
public:
    // Calls visit(board, next move, result) for each position until it returns true.
    template<typename Visit>
    void walk(std::string_view body, std::stop_token stop, Visit visit)
    {
        Bytes bytes(body);
        const auto tag_count = bytes.integer<std::uint32_t>();
        const auto result_code = bytes.integer<std::uint8_t>();
        const auto result_index = bytes.integer<std::uint32_t>();
        if (result_code > static_cast<std::uint8_t>(Result::draw) || tag_count > max_game_events) {
            throw std::runtime_error("invalid binary game header");
        }
        if (result_index > max_game_events) throw std::runtime_error("invalid binary result position");
        const auto result = static_cast<Result>(result_code);
        setup_.clear();
        for (std::uint32_t i = 0; i < tag_count; ++i) {
            const auto name = bytes.read(bytes.integer<std::uint32_t>());
            const auto value = bytes.read(bytes.integer<std::uint32_t>());
            if (name == "FEN" || name == "SetUp" || name == "Variant") setup_.emplace_back(name, value);
        }
        replay_ = setup_.empty() ? standard_ : Replay(setup_);

        std::size_t depth = 0;
        for (std::uint32_t i = 0; i < result_index; ++i) {
            if ((i & 255) == 0 && stop.stop_requested()) throw std::runtime_error("position scan cancelled");
            const auto event = read_game_event(bytes);
            if (event.kind == EventKind::branch) {
                if (++depth > max_variation_depth) throw std::runtime_error("variation exceeds the nesting limit");
            } else if (event.kind == EventKind::end_branch) {
                if (!depth) throw std::runtime_error("unmatched variation");
                --depth;
            } else if (!depth && event.kind == EventKind::move) {
                const auto move = replay_.decode_move(event.value);
                if (!replay_.legal(move)) throw std::runtime_error("illegal move in binary game");
                if (visit(replay_.board(), move, result)) return;
                replay_.apply(move);
            }
        }
        if (depth) throw std::runtime_error("unmatched variation");
        visit(replay_.board(), chess::Move(chess::Move::NO_MOVE), result);
    }

private:
    const Replay standard_{Tags{}};
    Replay replay_{standard_};
    Tags setup_;
};

// Piece and pawn counts never grow, and a pawn never returns to its home rank. Once a game
// has less than the target in any of these, the target is out of reach.
class Reachability {
public:
    explicit Reachability(const chess::Board& target)
        : sides_{Side(target, chess::Color::WHITE), Side(target, chess::Color::BLACK)} {}

    [[nodiscard]] bool lost(const chess::Board& board) const
    {
        return lost(Side(board, chess::Color::WHITE), sides_[0]) || lost(Side(board, chess::Color::BLACK), sides_[1]);
    }

private:
    struct Side {
        Side(const chess::Board& board, chess::Color color)
            : pieces(board.us(color).count()), pawns(board.pieces(chess::PieceType::PAWN, color).count()),
              home(board.pieces(chess::PieceType::PAWN, color).getBits() &
                  (color == chess::Color::WHITE ? 0xFF00ULL : 0xFF000000000000ULL)) {}
        int pieces;
        int pawns;
        std::uint64_t home;
    };

    static bool lost(const Side& now, const Side& target)
    {
        return now.pieces < target.pieces || now.pawns < target.pawns || (target.home & ~now.home) != 0;
    }

    std::array<Side, 2> sides_;
};

std::size_t position_workers(std::uint64_t total)
{
    return total == 0 ? 0 : static_cast<std::size_t>(std::clamp<std::uint64_t>(total / 1024, 1, worker_count()));
}

bool same_position(const chess::Board& board, const chess::Board& target)
{
    if (board.hash() != target.hash() || board.chess960() != target.chess960() ||
        board.sideToMove() != target.sideToMove() || board.enpassantSq() != target.enpassantSq() ||
        board.castlingRights() != target.castlingRights()) return false;
    for (int square = 0; square < 64; ++square) {
        if (board.at(chess::Square(square)) != target.at(chess::Square(square))) return false;
    }
    return true;
}

// positions.idx: a header, then one signature per base record in database order.
constexpr std::string_view position_magic = "OCDBPX\r\n";
constexpr std::uint32_t position_version = 1;
constexpr std::size_t position_header_size = 32;
constexpr std::uint64_t position_block = 1 << 20;
constexpr std::uint64_t max_memory_signatures = 256ULL * 1024 * 1024 / sizeof(Signature);
static_assert(std::endian::native == std::endian::little && sizeof(Signature) == 64);

fs::path position_file(const GameSource& source) { return source.path / "positions.idx"; }

// Identifies the base records by sampling both files, and the position keys by hashing fixed positions.
// A copied index or a rules library with other keys would otherwise hide matching games.
std::string position_header(const GameSource& source)
{
    std::uint64_t hash = 0xcbf29ce484222325;
    const auto mix = [&hash](std::string_view bytes) {
        for (const unsigned char byte : bytes) hash = (hash ^ byte) * 0x100000001b3;
    };
    std::string number;
    const auto mix_number = [&](std::uint64_t value) {
        number.clear();
        append_integer(number, value);
        mix(number);
    };
    for (const auto* name : {"games.idx", "moves.dat"}) {
        constexpr std::uint64_t sample = 65536;
        auto file = open_file(source.path / name);
        const auto size = fs::file_size(source.path / name);
        mix_number(size);
        std::string bytes(static_cast<std::size_t>(std::min(size, sample)), '\0');
        for (const auto offset : {std::uint64_t{0}, (size - bytes.size()) / 2, size - bytes.size()}) {
            file.seekg(static_cast<std::streamoff>(offset));
            read(file, bytes.data(), bytes.size());
            mix(bytes);
        }
    }
    for (const auto* fen : {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/1b4bq/8/3pP3/8/8/7B/R3K2R w KQkq d6 0 1", "8/5k2/3p4/1p1Pp2p/pP2Pp1P/P4P1K/8/8 b - - 99 50"}) {
        mix_number(Replay({{"FEN", fen}}).board().hash());
    }
    std::string header(position_magic);
    append_integer(header, position_version);
    append_integer(header, static_cast<std::uint32_t>(sizeof(Signature)));
    append_integer(header, source.games);
    append_integer(header, hash);
    return header;
}

bool has_saved_positions(const GameSource& source)
{
    std::error_code error;
    const auto size = fs::file_size(position_file(source), error);
    if (error || size != position_header_size + source.games * sizeof(Signature)) return false;
    try {
        std::string header(position_header_size, '\0');
        auto file = open_file(position_file(source));
        read(file, header.data(), header.size());
        return header == position_header(source);
    } catch (const std::exception&) {
        return false;
    }
}

void sign_games(const GameSource& source, std::uint64_t start, std::span<Signature> signatures,
    std::stop_token stop, const SortObserver& observer)
{
    parallel_scan(signatures.size(), position_workers(signatures.size()), stop, observer,
        [&](std::size_t, std::uint64_t first, std::uint64_t last, auto& scanned, std::stop_token token) {
            TableReader input(source);
            MainLineWalker walker;
            auto reported = first;
            for (auto row = first; row < last; ++row) {
                if (((row - first) & 511) == 0) {
                    if (token.stop_requested()) throw std::runtime_error("index cancelled");
                    scanned += row - reported;
                    reported = row;
                }
                auto& bits = signatures[static_cast<std::size_t>(row)];
                bits = {};
                walker.walk(input.body(start + row, false), token, [&](const chess::Board& board, chess::Move, Result) {
                    mark_position(bits, board.hash());
                    return false;
                });
            }
            scanned += last - reported;
        });
    if (stop.stop_requested()) throw std::runtime_error("index cancelled");
}

// Writes the index in blocks, so its size does not depend on memory.
void save_positions(const GameSource& source, std::stop_token stop, const SortObserver& observer)
{
    const auto target = position_file(source);
    const FileLock lock(source.path / "positions.lock");
    if (has_saved_positions(source)) return;
    const auto staging = source.path / "positions.pending";
    try {
        fs::remove(staging); // Recover a build interrupted before publication.
        auto output = create_file(staging);
        write(output, position_header(source));
        std::vector<Signature> block(static_cast<std::size_t>(std::min(source.games, position_block)));
        for (std::uint64_t start = 0; start < source.games; start += block.size()) {
            block.resize(static_cast<std::size_t>(std::min(source.games - start, position_block)));
            sign_games(source, start, block, stop, [&](std::uint64_t scanned, std::uint64_t) {
                if (observer) observer(start + scanned, source.games);
            });
            write(output, {reinterpret_cast<const char*>(block.data()), block.size() * sizeof(Signature)});
        }
        output.close();
        flush_file(staging);
        fs::rename(staging, target);
    } catch (...) {
        std::error_code ignored;
        fs::remove(staging, ignored);
        throw;
    }
}

struct PositionSlice {
    GameSelection matches;
    std::unordered_map<std::uint16_t, OpeningMove> moves;
    std::uint32_t ended = 0;
};

}

// One worker's view of an index. Saved signatures are read in blocks, and no file stays open between searches.
class PositionIndex::Reader {
public:
    explicit Reader(const PositionIndex* index) : index_(index) {}

    [[nodiscard]] bool candidate(std::size_t source, std::uint64_t game, std::uint64_t key)
    {
        if (!index_) return true;
        const auto& part = index_->parts_.at(source);
        if (!part.saved) return part.signatures.empty() || may_contain(part.signatures.at(static_cast<std::size_t>(game)), key);
        if (source != source_) {
            file_ = open_file(position_file(part.source));
            source_ = source;
            block_.clear();
        }
        if (game < first_ || game - first_ >= block_.size()) {
            first_ = game;
            block_.resize(static_cast<std::size_t>(std::min<std::uint64_t>(part.source.games - game, 1024)));
            file_.seekg(static_cast<std::streamoff>(position_header_size + game * sizeof(Signature)));
            read(file_, reinterpret_cast<char*>(block_.data()), block_.size() * sizeof(Signature));
        }
        return may_contain(block_[static_cast<std::size_t>(game - first_)], key);
    }

private:
    const PositionIndex* index_;
    std::size_t source_ = std::numeric_limits<std::size_t>::max();
    std::uint64_t first_ = 0;
    std::vector<Signature> block_;
    std::ifstream file_;
};

bool PositionIndex::covers(std::span<const GameSource> sources) const
{
    return std::ranges::equal(parts_, sources, {}, &Part::source);
}

bool PositionIndex::saved() const { return std::ranges::all_of(parts_, &Part::saved); }

std::shared_ptr<const PositionIndex> PositionIndex::open(std::span<const GameSource> sources)
{
    auto index = std::make_shared<PositionIndex>();
    for (const auto& source : sources) index->parts_.push_back({source, has_saved_positions(source), {}});
    return index;
}

std::expected<std::shared_ptr<const PositionIndex>, std::string> PositionIndex::build(
    std::span<const GameSource> sources, std::stop_token stop, const SortObserver& observer, std::uint64_t min_games)
{
    try {
        const auto offsets = source_offsets(sources);
        const auto total = offsets.back();
        auto index = std::make_shared<PositionIndex>();
        std::uint64_t in_memory = 0;
        for (std::size_t i = 0; i < sources.size(); ++i) {
            if (stop.stop_requested()) throw std::runtime_error("index cancelled");
            const auto& source = sources[i];
            auto& part = index->parts_.emplace_back(source);
            if (source.games == 0 || source.games < min_games) continue;
            const SortObserver progress = [&](std::uint64_t scanned, std::uint64_t) {
                if (observer) observer(offsets[i] + scanned, total);
            };
            part.saved = has_saved_positions(source);
            if (part.saved) continue;
            try {
                save_positions(source, stop, progress);
                part.saved = true;
            } catch (const std::exception&) {
                // A read-only folder or a full disk. A cancelled build and a damaged game fail again below.
                if (stop.stop_requested()) throw;
                if (source.games > max_memory_signatures - in_memory) continue;
                part.signatures.resize(static_cast<std::size_t>(source.games));
                sign_games(source, 0, part.signatures, stop, progress);
                in_memory += source.games;
            }
        }
        if (observer) observer(total, total);
        return index;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<OpeningTree, std::string> search_position(std::span<const GameSource> sources,
    const PositionQuery& query, const PositionIndex* index, std::stop_token stop, const SortObserver& observer)
{
    try {
        if (query.fen.empty()) throw std::runtime_error("enter a position FEN");
        if (index && !index->covers(sources)) throw std::runtime_error("position index belongs to a different source");
        const Replay target({{"FEN", query.fen}, {"Variant", query.chess960 ? "Chess960" : "Standard"}});
        const Reachability reachable(target.board());
        const auto offsets = source_offsets(sources);
        const auto total = offsets.back();
        std::vector<PositionSlice> slices(position_workers(total));
        parallel_scan(total, slices.size(), stop, observer,
            [&](std::size_t slice, auto first, auto last, auto& scanned, std::stop_token token) {
                auto& out = slices[slice];
                MainLineWalker walker;
                scan_rows(sources, offsets, first, last, nullptr, scanned, token,
                    [&](std::uint64_t row, std::string_view body) {
                        walker.walk(body, token, [&](const chess::Board& board, chess::Move move, Result result) {
                            if (!same_position(board, target.board())) return reachable.lost(board);
                            out.matches.push_back(static_cast<std::uint32_t>(row));
                            if (move == chess::Move::NO_MOVE) {
                                ++out.ended;
                                return true;
                            }
                            auto& item = out.moves[encode_move(move)];
                            if (item.san.empty()) {
                                const bool null = move == chess::Move::NULL_MOVE;
                                item.san = null ? "Z0" : chess::uci::moveToSan(board, move);
                                item.uci = null ? "0000" : chess::uci::moveToUci(move, board.chess960());
                            }
                            switch (result) {
                            case Result::white_win: ++item.white; break;
                            case Result::black_win: ++item.black; break;
                            case Result::draw: ++item.draws; break;
                            case Result::unfinished: ++item.unfinished; break;
                            }
                            return true;
                        });
                    }, [reader = PositionIndex::Reader(index), key = target.board().hash()](std::size_t source, std::uint64_t game) mutable {
                        return reader.candidate(source, game, key);
                    });
            });
        if (observer) observer(total, total);
        OpeningTree tree;
        for (const auto& slice : slices) {
            if (stop.stop_requested()) throw std::runtime_error("search cancelled");
            tree.matches.append_range(slice.matches);
            tree.ended += slice.ended;
            for (const auto& [code, item] : slice.moves) {
                const auto found = std::ranges::find(tree.moves, item.uci, &OpeningMove::uci);
                if (found == tree.moves.end()) tree.moves.push_back(item);
                else {
                    found->white += item.white;
                    found->draws += item.draws;
                    found->black += item.black;
                    found->unfinished += item.unfinished;
                }
            }
        }
        std::ranges::sort(tree.moves, [](const auto& a, const auto& b) {
            return a.games() == b.games() ? a.san < b.san : a.games() > b.games();
        });
        if (stop.stop_requested()) throw std::runtime_error("search cancelled");
        return tree;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<GameSelection, std::string> filter_games(std::span<const GameSource> sources, const GameFilter& filter,
    std::stop_token stop, const SortObserver& observer, const GameSelection* position_matches)
{
    try {
        if (!filter.year.empty() && (filter.year.size() != 4 || !std::ranges::all_of(filter.year, digit))) {
            throw std::runtime_error("enter a four-digit year");
        }
        const auto offsets = source_offsets(sources);
        GameSelection scoped;
        const auto* position = std::get_if<PositionQuery>(&filter.scope);
        if (position && !position_matches) {
            auto tree = search_position(sources, *position, PositionIndex::open(sources).get(), stop, observer);
            if (!tree) return std::unexpected(tree.error());
            if (filter.player.empty() && filter.event.empty() && filter.year.empty()) return std::move(tree->matches);
            scoped = std::move(tree->matches);
            position_matches = &scoped;
        }
        if (!position) position_matches = nullptr;
        const auto total = position_matches ? position_matches->size() : offsets.back();
        const auto* player_scope = std::get_if<std::string>(&filter.scope);
        const auto* tournament_scope = std::get_if<TournamentKey>(&filter.scope);
        std::vector<GameSelection> matches(scan_count(total));
        parallel_scan(total, matches.size(), stop, observer,
            [&](std::size_t slice, std::uint64_t first, std::uint64_t last, auto& scanned, std::stop_token work_stop) {
                HeaderProjection header;
                std::string derived;
                TextFilter player(filter.player);
                TextFilter event(filter.event);
                const auto visit = [&](std::uint64_t row, std::string_view body) {
                    if (!filter.year.empty() && !matches_year(header.sort_value(body, "Date", derived), filter.year)) return;
                    if (!filter.event.empty() && !event.matches(header.sort_value(body, "Event", derived))) return;
                    if (!filter.player.empty() && !player.matches(header.sort_value(body, "White", derived)) &&
                        !player.matches(header.sort_value(body, "Black", derived))) return;
                    if (player_scope && header.sort_value(body, "White", derived) != *player_scope &&
                        header.sort_value(body, "Black", derived) != *player_scope) return;
                    if (tournament_scope) {
                        if (header.sort_value(body, "Event", derived) != tournament_scope->event ||
                            header.sort_value(body, "Site", derived) != tournament_scope->site ||
                            header.catalog_headers(body).edition != tournament_scope->edition) return;
                    }
                    matches[slice].push_back(position_matches ? (*position_matches)[row] : static_cast<std::uint32_t>(row));
                };
                if (position_matches) scan_rows(sources, offsets, first, last, position_matches, scanned, work_stop, visit);
                else scan_rows(sources, offsets, first, last, nullptr, scanned, work_stop, visit);
            });
        if (observer) observer(total, total);
        if (stop.stop_requested()) throw std::runtime_error("filter cancelled");
        if (matches.empty()) return GameSelection{};
        if (matches.size() == 1) return std::move(matches.front());
        const auto count = std::accumulate(matches.begin(), matches.end(), std::size_t{0},
            [](std::size_t size, const auto& slice) { return size + slice.size(); });
        GameSelection selection;
        selection.reserve(count);
        for (const auto& slice : matches) {
            if (stop.stop_requested()) throw std::runtime_error("filter cancelled");
            selection.append_range(slice);
        }
        return selection;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<GameOrder, std::string> sort_games(std::span<const GameSource> sources, std::size_t column,
    std::stop_token stop, const SortObserver& observer, const GameSelection* selection)
{
    try {
        const auto columns = game_columns();
        if (column >= columns.size()) {
            throw std::runtime_error("unknown game column");
        }
        const auto offsets = source_offsets(sources);
        const auto total = selection ? selection->size() : offsets.back();
        const auto tag = columns[column].tag;
        std::vector<std::uint32_t> keys(static_cast<std::size_t>(total));

        std::vector<SortSlice> slices(scan_count(total));
        parallel_scan(total, slices.size(), stop, observer,
            [&](std::size_t index, std::uint64_t first, std::uint64_t last, auto& scanned, std::stop_token work_stop) {
                auto& slice = slices[index];
                HeaderProjection header;
                std::string derived;
                const auto visit = [&](std::uint64_t row, std::string_view body) {
                    const auto value = header.sort_value(body, tag, derived);
                    if (value.empty()) return;
                    auto found = slice.ids.find(value);
                    if (found == slice.ids.end()) {
                        found = slice.ids.emplace(std::string(value), static_cast<std::uint32_t>(slice.text.size())).first;
                        slice.text.push_back(&found->first);
                    }
                    keys[row] = found->second;
                };
                if (selection) scan_rows(sources, offsets, first, last, selection, scanned, work_stop, visit);
                else scan_rows(sources, offsets, first, last, nullptr, scanned, work_stop, visit);
            });

        // Merge the slice dictionaries and translate each slice's keys to global text IDs.
        std::unordered_map<std::string_view, std::uint32_t, TextHash, std::equal_to<>> dictionary;
        std::vector<std::string_view> text{std::string_view{}};
        std::vector<std::uint32_t> remap;
        for (std::size_t i = 0; i < slices.size(); ++i) {
            const auto& slice = slices[i];
            remap.assign(slice.text.size(), 0);
            for (std::size_t id = 1; id < slice.text.size(); ++id) {
                if ((id & 32767) == 0 && stop.stop_requested()) throw std::runtime_error("sort cancelled");
                const auto [found, inserted] = dictionary.try_emplace(*slice.text[id], static_cast<std::uint32_t>(text.size()));
                if (inserted) text.push_back(found->first);
                remap[id] = found->second;
            }
            const auto last = total * (i + 1) / slices.size();
            for (auto game = total * i / slices.size(); game < last; ++game) {
                keys[game] = remap[keys[game]];
            }
        }
        if (observer) observer(total, total);
        if (stop.stop_requested()) throw std::runtime_error("sort cancelled");

        std::vector<std::uint32_t> distinct(text.size() - 1);
        std::iota(distinct.begin(), distinct.end(), 1u);
#ifdef _WIN32
        const auto collated = windows_sort_keys(text, stop);
#endif
        const auto less = [&](std::uint32_t left, std::uint32_t right) {
#ifdef _WIN32
            if (!collated.empty()) return collated[left] < collated[right];
#endif
            return natural_less(text[left], text[right]);
        };
        std::size_t comparisons = 0;
        std::ranges::sort(distinct, [&](std::uint32_t left, std::uint32_t right) {
            if ((++comparisons & 32767) == 0 && stop.stop_requested()) throw std::runtime_error("sort cancelled");
            return less(left, right);
        });
        std::vector<std::uint32_t> ranks(text.size());
        std::uint32_t groups = 0;
        std::uint32_t previous = 0;
        for (const auto id : distinct) {
            if (previous == 0 || less(previous, id)) ++groups;
            ranks[id] = groups - 1;
            previous = id;
        }
        ranks[0] = groups;
        std::vector<std::uint32_t> counts(static_cast<std::size_t>(groups) + 1);
        for (const auto key : keys) ++counts[ranks[key]];

        GameOrder order;
        order.rows.resize(keys.size());
        order.groups.resize(counts.size());
        std::exclusive_scan(counts.begin(), counts.end(), order.groups.begin(), 0u);
        auto next = order.groups;
        for (std::size_t i = 0; i < keys.size(); ++i) {
            if ((i & 32767) == 0 && stop.stop_requested()) throw std::runtime_error("sort cancelled");
            order.rows[next[ranks[keys[i]]]++] = static_cast<std::uint32_t>(i);
        }
        return order;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<GameTablePage, std::string> game_table_page(
    std::span<const GameSource> sources, std::uint64_t first, std::uint32_t limit,
    const GameOrder* order, bool descending, std::stop_token stop, const GameSelection* selection,
    std::vector<GameReference>* references)
{
    try {
        const auto offsets = source_offsets(sources);
        const auto total = selection ? selection->size() : offsets.back();
        if (order && order->rows.size() != total) throw std::runtime_error("game order is stale");
        if (first >= total) {
            if (references) references->clear();
            return GameTablePage{};
        }
        std::vector<std::unique_ptr<TableReader>> readers(sources.size());
        GameTablePage page;
        std::vector<GameReference> locations;
        const auto count = std::min<std::uint64_t>(limit, total - first);
        page.reserve(static_cast<std::size_t>(count));
        if (references) locations.reserve(static_cast<std::size_t>(count));
        HeaderProjection header;
        std::string derived;
        const auto columns = game_columns();
        for (std::uint64_t i = 0; i < count; ++i) {
            if (stop.stop_requested()) throw std::runtime_error("page cancelled");
            const auto rowIndex = order ? order->ordinal(static_cast<std::size_t>(first + i), descending) : first + i;
            if (rowIndex >= total) throw std::runtime_error("game order is out of range");
            const auto game = selection ? (*selection)[rowIndex] : rowIndex;
            if (game >= offsets.back()) throw std::runtime_error("game selection is out of range");
            const auto source = static_cast<std::size_t>(std::ranges::upper_bound(offsets, game) - offsets.begin() - 1);
            if (!readers[source]) readers[source] = std::make_unique<TableReader>(sources[source]);
            const auto local = game - offsets[source];
            if (references) locations.push_back({source, local});
            header.reset(readers[source]->body(local));
            auto& row = page.emplace_back();
            row.reserve(columns.size());
            for (const auto& column : columns) {
                row.emplace_back(header.value(column.tag, derived));
            }
        }
        if (references) *references = std::move(locations);
        return page;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<std::uint64_t, std::string> import_pgn(
    std::istream& input, const fs::path& destination, PgnEncoding encoding, std::stop_token stop, const ImportObserver& observer)
{
    std::uint64_t parsed = 0;
    try {
        if (!destination.has_filename()) {
            throw std::runtime_error("give the destination database directory a name");
        }
        DatabaseWriter database(destination);
        std::stop_source internal_stop;
        std::stop_callback forward_stop(stop, [&internal_stop] { internal_stop.request_stop(); });
        const auto work_stop = internal_stop.get_token();
        // Cut the input into chunks of whole games, then parse, replay, and encode the chunks in parallel.
        PgnChunker chunker(input, work_stop, 256, 2 * 1024 * 1024);
        bool truncated = false;
        OrderedJobs<Batch> jobs([&](Batch&& batch) {
            database.append(batch.bodies, batch.sizes);
            chunker.recycle(std::move(batch.buffer));
            parsed = database.count();
            if (!batch.error.empty()) {
                if (!batch.replay_error) {
                    throw std::runtime_error(batch.error);
                }
                ++parsed;
                throw std::runtime_error("game " + std::to_string(parsed) + ": " + batch.error);
            }
            truncated = batch.truncated;
            if (observer) {
                observer({database.count(), batch.bytes_read});
            }
        });
        try {
            while (auto chunk = chunker.next()) {
                jobs.submit([chunk = std::move(*chunk), encoding, work_stop]() mutable {
                    return parse_batch(std::move(chunk), encoding, work_stop);
                });
            }
            jobs.finish();
        } catch (...) {
            internal_stop.request_stop();
            throw;
        }
        if (truncated) {
            // The final chunk stopped inside an oversized game, so its reader should have failed.
            throw std::runtime_error("PGN game exceeds the byte limit");
        }
        if (parsed == 0) {
            throw std::runtime_error("input contains no PGN games");
        }
        if (stop.stop_requested()) {
            throw std::runtime_error("import cancelled");
        }
        return database.finish();
    } catch (const std::exception& error) {
        return std::unexpected("import after reading " + std::to_string(parsed) + " games: " + error.what());
    }
}

std::expected<std::uint64_t, std::string> save_databases(
    std::span<const fs::path> sources, const fs::path& destination, std::stop_token stop)
{
    try {
        if (sources.empty() || !destination.has_filename()) {
            throw std::runtime_error("select populated databases and a new destination");
        }
        DatabaseWriter output(destination);
        for (const auto& source : sources) {
            DatabaseReader input(source);
            append_database(input, output, stop, [](std::string_view body) { return body; });
        }
        if (stop.stop_requested()) {
            throw std::runtime_error("save cancelled");
        }
        return output.finish();
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<NameNormalization, std::string> normalize_player_names(std::span<const GameSource> sources,
    const fs::path& names_file, const fs::path& destination, std::stop_token stop, const ImportObserver& observer)
{
    try {
        if (sources.empty() || !destination.has_filename()) throw std::runtime_error("select games and a new database folder");
        const auto names = load_player_names(names_file, stop);
        if (names.empty()) throw std::runtime_error("enter name parts for at least one alias");
        if (stop.stop_requested()) throw std::runtime_error("player-name job cancelled");
        DatabaseWriter output(destination);
        NameNormalization result;
        std::uint64_t bytes = 0;
        std::string rewritten;
        for (const auto& source : sources) {
            DatabaseReader input(source.path);
            if (input.count() != source.games) throw std::runtime_error("database changed since it was opened");
            append_database(input, output, stop, [&](std::string_view body) {
                bytes += body.size();
                ++result.games;
                if (observer && (result.games & 4095) == 0) observer({result.games, bytes});
                return replace_player_tags(body, names, rewritten, result.replacements);
            });
        }
        if (observer) observer({result.games, bytes});
        if (stop.stop_requested()) throw std::runtime_error("player-name job cancelled");
        result.games = output.finish();
        return result;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<std::vector<GameHeaders>, std::string> game_headers(
    const fs::path& database, std::uint64_t first, std::uint32_t limit)
{
    try {
        DatabaseReader input(database);
        std::vector<GameHeaders> rows;
        if (first >= input.count() || limit == 0) {
            return rows;
        }
        const auto count = std::min<std::uint64_t>(limit, input.count() - first);
        rows.reserve(static_cast<std::size_t>(count));
        input.seek(first);
        std::string body;
        for (std::uint64_t i = 0; i < count; ++i) {
            input.next(body);
            const auto game = decode(body, true);
            rows.push_back({std::string(tag(game.tags, "White")), std::string(tag(game.tags, "Black")),
                std::string(result_text(game.result)), std::string(tag(game.tags, "Event")), std::string(tag(game.tags, "Date"))});
        }
        return rows;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<std::uint64_t, std::string> export_pgn(const fs::path& database, std::ostream& output, std::stop_token stop)
{
    std::uint64_t count = 0;
    try {
        DatabaseReader input(database);
        std::stop_source internal_stop;
        std::stop_callback forward_stop(stop, [&internal_stop] { internal_stop.request_stop(); });
        const auto work_stop = internal_stop.get_token();
        OrderedJobs<PgnText> jobs([&](PgnText&& pgn) {
            output.write(pgn.text.data(), static_cast<std::streamsize>(pgn.text.size()));
            if (!output) {
                throw std::runtime_error("cannot write PGN output");
            }
            count += pgn.games;
            if (!pgn.error.empty()) {
                throw std::runtime_error(pgn.error);
            }
        });
        try {
            constexpr std::size_t batch_games = 256;
            constexpr std::size_t batch_bytes = 1024 * 1024;
            std::string body;
            std::uint64_t game = 0;
            while (game < input.count()) {
                if (stop.stop_requested()) {
                    throw std::runtime_error("export cancelled");
                }
                Batch batch;
                std::exception_ptr read_error;
                try {
                    while (game < input.count() && batch.sizes.size() < batch_games && batch.bodies.size() < batch_bytes) {
                        input.next(body);
                        batch.bodies.append(body);
                        batch.sizes.push_back(body.size());
                        ++game;
                    }
                } catch (...) {
                    read_error = std::current_exception();
                }
                if (!batch.sizes.empty()) {
                    jobs.submit([batch = std::move(batch), work_stop] { return format_batch(batch, work_stop); });
                }
                if (read_error) {
                    // Write the complete games before the damaged record, as a sequential export would.
                    jobs.finish();
                    std::rethrow_exception(read_error);
                }
            }
            jobs.finish();
        } catch (...) {
            internal_stop.request_stop();
            throw;
        }
        input.finish();
        if (stop.stop_requested()) {
            throw std::runtime_error("export cancelled");
        }
        return count;
    } catch (const std::exception& error) {
        return std::unexpected("export after " + std::to_string(count) + " complete games: " + error.what());
    }
}

std::expected<std::uint64_t, std::string> export_databases(
    std::span<const fs::path> sources, const fs::path& destination, std::stop_token stop)
{
    auto staging = destination;
    bool created = false;
    try {
        if (sources.empty()) {
            throw std::runtime_error("there are no games to export");
        }
        if (fs::exists(destination)) {
            throw std::runtime_error("destination already exists");
        }
        std::random_device random;
        staging = destination.parent_path() / (".homebase-export-" + std::to_string(random()) + "-" + std::to_string(random()));
        auto file = create_file(staging);
        created = true;
        std::uint64_t count = 0;
        for (const auto& source : sources) {
            const auto result = export_pgn(source, file, stop);
            if (!result) {
                throw std::runtime_error(result.error());
            }
            count += *result;
        }
        file.close();
        if (stop.stop_requested()) {
            throw std::runtime_error("export cancelled");
        }
#ifdef _WIN32
        if (!MoveFileW(staging.c_str(), destination.c_str())) {
            const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
            throw fs::filesystem_error("cannot publish PGN export", staging, destination, error);
        }
#else
        // Link in the same directory to publish atomically without replacing an existing name.
        fs::create_hard_link(staging, destination);
        std::error_code ignored;
        fs::remove(staging, ignored);
#endif
        return count;
    } catch (const std::exception& error) {
        if (created) {
            std::error_code ignored;
            fs::remove(staging, ignored);
        }
        return std::unexpected(error.what());
    }
}

}
