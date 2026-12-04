#include <chesscore/database.hpp>

#include "pgn/pgn.hpp"

#include <array>
#include <algorithm>
#include <concepts>
#include <deque>
#include <fstream>
#include <future>
#include <stdexcept>
#include <string_view>
#include <thread>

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
    for (std::size_t i = 0; i < sizeof(Integer); ++i) {
        bytes.push_back(static_cast<char>((static_cast<std::uint64_t>(value) >> (8 * i)) & 0xff));
    }
}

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
};

Batch encode_batch(std::vector<Game> games, std::uint64_t first, std::uint64_t bytes_read, std::stop_token stop)
{
    Batch batch;
    batch.bytes_read = bytes_read;
    batch.sizes.reserve(games.size());
    std::string body;
    for (auto& game : games) {
        if (stop.stop_requested()) {
            throw std::runtime_error("import cancelled");
        }
        try {
            resolve_moves(game);
            encode(game, body);
        } catch (const std::exception& error) {
            throw std::runtime_error("game " + std::to_string(first) + ": " + error.what());
        }
        batch.bodies.append(body);
        batch.sizes.push_back(body.size());
        ++first;
    }
    return batch;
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
        PgnReader reader(input, encoding, work_stop);
        const auto workers = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
        constexpr std::size_t batch_games = 256;
        constexpr std::uint64_t batch_bytes = 2 * 1024 * 1024;
        std::deque<std::future<Batch>> pending;
        auto write_oldest = [&] {
            auto batch = pending.front().get();
            pending.pop_front();
            database.append(batch.bodies, batch.sizes);
            if (observer) {
                observer({database.count(), batch.bytes_read});
            }
        };
        try {
            bool more = true;
            while (more) {
                std::vector<Game> games;
                games.reserve(batch_games);
                const auto first = parsed + 1;
                const auto bytes_before = reader.bytes_read();
                do {
                    if (auto game = reader.next()) {
                        games.push_back(std::move(*game));
                        ++parsed;
                    } else {
                        more = false;
                    }
                } while (more && games.size() < batch_games && reader.bytes_read() - bytes_before < batch_bytes);
                if (games.empty()) {
                    break;
                }
                pending.push_back(std::async(std::launch::async, encode_batch, std::move(games), first, reader.bytes_read(), work_stop));
                if (pending.size() >= workers) {
                    write_oldest();
                }
            }
            while (!pending.empty()) {
                write_oldest();
            }
        } catch (...) {
            internal_stop.request_stop();
            throw;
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
        std::string body;
        while (count < input.count()) {
            if (stop.stop_requested()) {
                throw std::runtime_error("export cancelled");
            }
            input.next(body);
            write_pgn(output, decode(body));
            ++count;
        }
        input.finish();
        return count;
    } catch (const std::exception& error) {
        return std::unexpected("export after " + std::to_string(count) + " complete games: " + error.what());
    }
}

std::expected<std::uint64_t, std::string> export_databases(
    std::span<const fs::path> sources, const fs::path& destination, std::stop_token stop)
{
    bool created = false;
    try {
        if (sources.empty()) {
            throw std::runtime_error("there are no games to export");
        }
        auto file = create_file(destination);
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
        return count;
    } catch (const std::exception& error) {
        if (created) {
            std::error_code ignored;
            fs::remove(destination, ignored);
        }
        return std::unexpected(error.what());
    }
}

}
