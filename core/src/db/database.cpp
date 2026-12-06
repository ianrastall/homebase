#include <chesscore/database.hpp>
#include <chesscore/game_table.hpp>

#include "game/game_columns.hpp"
#include "pgn/pgn.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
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

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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

Game decode(std::string_view body, bool headers_only = false)
{
    Bytes bytes(body);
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
    if (headers_only) {
        return game;
    }
    // Moves take two bytes, so this covers typical games without regrowth.
    game.events.reserve(body.size() / 2);
    while (!bytes.empty()) {
        if (game.events.size() == max_game_events) {
            throw std::runtime_error("binary game exceeds the event limit");
        }
        const auto code = bytes.integer<std::uint8_t>();
        if ((code & 1) == 0) {
            const auto high = bytes.integer<std::uint8_t>();
            game.events.push_back({EventKind::move, static_cast<std::uint16_t>(code | (high << 8)), {}});
            continue;
        }
        const auto kind = static_cast<EventKind>(code);
        switch (kind) {
        case EventKind::comment:
        case EventKind::line_comment:
            game.events.push_back({kind, 0, bytes.text()});
            break;
        case EventKind::nag:
            game.events.push_back({kind, bytes.integer<std::uint16_t>(), {}});
            break;
        case EventKind::branch:
        case EventKind::end_branch:
            game.events.push_back({kind, 0, {}});
            break;
        default:
            throw std::runtime_error("unknown binary game event");
        }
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
    explicit DatabaseReader(const fs::path& directory)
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
        : count_(DatabaseReader(source.path).count()), index_(source.path / "games.idx"), moves_(source.path / "moves.dat")
    {
        if (count_ != source.games) {
            throw std::runtime_error("database changed since it was opened");
        }
    }

    std::string_view body(std::uint64_t game)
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
        return moves_.at(offset, length);
    }

private:
    std::uint64_t count_;
    ReadMapping index_;
    ReadMapping moves_;
};
#else
class TableReader {
public:
    explicit TableReader(const GameSource& source) : input_(source.path)
    {
        if (input_.count() != source.games) {
            throw std::runtime_error("database changed since it was opened");
        }
    }

    std::string_view body(std::uint64_t game)
    {
        if (game != next_) {
            input_.seek(game);
        }
        input_.next(body_);
        next_ = game + 1;
        return body_;
    }

private:
    DatabaseReader input_;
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

template<typename Selection, typename Visit>
void scan_rows(std::span<const GameSource> sources, std::span<const std::uint64_t> offsets,
    std::uint64_t first, std::uint64_t last, Selection selection,
    std::atomic<std::uint64_t>& scanned, std::stop_token stop, Visit visit)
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
            if (((row - first) & 32767) == 0) {
                if (stop.stop_requested()) throw std::runtime_error("scan cancelled");
                scanned += row - reported;
                reported = row;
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
        return GameSource{directory, DatabaseReader(directory).count()};
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<GameSelection, std::string> filter_games(std::span<const GameSource> sources, const GameFilter& filter,
    std::stop_token stop, const SortObserver& observer)
{
    try {
        if (!filter.year.empty() && (filter.year.size() != 4 || !std::ranges::all_of(filter.year, digit))) {
            throw std::runtime_error("enter a four-digit year");
        }
        const auto offsets = source_offsets(sources);
        const auto total = offsets.back();
        std::vector<GameSelection> matches(scan_count(total));
        parallel_scan(total, matches.size(), stop, observer,
            [&](std::size_t slice, std::uint64_t first, std::uint64_t last, auto& scanned, std::stop_token work_stop) {
                HeaderProjection header;
                std::string derived;
                TextFilter player(filter.player);
                TextFilter event(filter.event);
                scan_rows(sources, offsets, first, last, nullptr, scanned, work_stop,
                    [&](std::uint64_t row, std::string_view body) {
                        if (!filter.year.empty() && !matches_year(header.sort_value(body, "Date", derived), filter.year)) return;
                        if (!filter.event.empty() && !event.matches(header.sort_value(body, "Event", derived))) return;
                        if (!filter.player.empty() && !player.matches(header.sort_value(body, "White", derived)) &&
                            !player.matches(header.sort_value(body, "Black", derived))) return;
                        matches[slice].push_back(static_cast<std::uint32_t>(row));
                    });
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
    const GameOrder* order, bool descending, std::stop_token stop, const GameSelection* selection)
{
    try {
        const auto offsets = source_offsets(sources);
        const auto total = selection ? selection->size() : offsets.back();
        if (order && order->rows.size() != total) throw std::runtime_error("game order is stale");
        if (first >= total) return GameTablePage{};
        std::vector<std::unique_ptr<TableReader>> readers(sources.size());
        GameTablePage page;
        const auto count = std::min<std::uint64_t>(limit, total - first);
        page.reserve(static_cast<std::size_t>(count));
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
            header.reset(readers[source]->body(game - offsets[source]));
            auto& row = page.emplace_back();
            row.reserve(columns.size());
            for (const auto& column : columns) {
                row.emplace_back(header.value(column.tag, derived));
            }
        }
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
            std::string body;
            Batch batch;
            for (std::uint64_t game = 0; game < input.count(); ++game) {
                if (stop.stop_requested()) {
                    throw std::runtime_error("save cancelled");
                }
                input.next(body);
                batch.bodies.append(body);
                batch.sizes.push_back(body.size());
                if (batch.bodies.size() >= 2 * 1024 * 1024) {
                    output.append(batch.bodies, batch.sizes);
                    batch.bodies.clear();
                    batch.sizes.clear();
                }
            }
            input.finish();
            output.append(batch.bodies, batch.sizes);
        }
        if (stop.stop_requested()) {
            throw std::runtime_error("save cancelled");
        }
        return output.finish();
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
