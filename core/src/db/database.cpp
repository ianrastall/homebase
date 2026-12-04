#include <chesscore/database.hpp>

#include "pgn/pgn.hpp"

#include <array>
#include <concepts>
#include <fstream>
#include <stdexcept>
#include <string_view>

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

Game decode(std::string_view body)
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

}

std::expected<std::uint64_t, std::string> import_pgn(
    std::istream& input, const fs::path& destination, PgnEncoding encoding, std::stop_token stop)
{
    std::uint64_t count = 0;
    try {
        if (!destination.has_filename()) {
            throw std::runtime_error("give the destination database directory a name");
        }
        StagedDatabase database(destination);
        auto index = create_file(database.path() / "games.idx");
        auto moves = create_file(database.path() / "moves.dat");
        PgnReader reader(input, encoding, stop);
        std::string body;
        std::string entry;
        std::uint64_t offset = 0;
        while (const auto game = reader.next()) {
            if (stop.stop_requested()) {
                throw std::runtime_error("import cancelled");
            }
            encode(*game, body);
            entry.clear();
            append_integer(entry, offset);
            append_integer(entry, static_cast<std::uint64_t>(body.size()));
            write(index, entry);
            write(moves, body);
            offset += body.size();
            ++count;
        }
        if (count == 0) {
            throw std::runtime_error("input contains no PGN games");
        }
        if (stop.stop_requested()) {
            throw std::runtime_error("import cancelled");
        }
        moves.close();
        index.close();
        std::string header(magic);
        append_integer(header, format_version);
        append_integer(header, count);
        append_integer(header, offset);
        auto header_file = create_file(database.path() / "header.bin");
        write(header_file, header);
        header_file.close();
        database.publish();
        return count;
    } catch (const std::exception& error) {
        return std::unexpected("import after " + std::to_string(count) + " complete games: " + error.what());
    }
}

std::expected<std::uint64_t, std::string> export_pgn(const fs::path& database, std::ostream& output, std::stop_token stop)
{
    std::uint64_t count = 0;
    try {
        auto header = open_file(database / "header.bin");
        std::array<char, magic.size() + sizeof(format_version) + 2 * sizeof(std::uint64_t)> header_bytes;
        read(header, header_bytes.data(), header_bytes.size());
        Bytes fields(std::string_view(header_bytes.data(), header_bytes.size()));
        if (fields.read(magic.size()) != magic || fields.integer<std::uint32_t>() != format_version) {
            throw std::runtime_error("unsupported OCDB prototype format");
        }
        const auto expected_count = fields.integer<std::uint64_t>();
        const auto moves_size = fields.integer<std::uint64_t>();
        const auto index_size = fs::file_size(database / "games.idx");
        if (index_size % index_record_size != 0 || index_size / index_record_size != expected_count ||
            moves_size != fs::file_size(database / "moves.dat")) {
            throw std::runtime_error("database files disagree with the header");
        }
        auto index = open_file(database / "games.idx");
        auto moves = open_file(database / "moves.dat");
        std::string body;
        std::array<char, index_record_size> entry;
        std::uint64_t offset = 0;
        while (count < expected_count) {
            if (stop.stop_requested()) {
                throw std::runtime_error("export cancelled");
            }
            read(index, entry.data(), entry.size());
            Bytes fields_for_game(std::string_view(entry.data(), entry.size()));
            const auto game_offset = fields_for_game.integer<std::uint64_t>();
            const auto length = fields_for_game.integer<std::uint64_t>();
            if (game_offset != offset || length == 0 || length > max_game_bytes || length > moves_size - offset) {
                throw std::runtime_error("invalid game body offset or length");
            }
            body.resize(static_cast<std::size_t>(length));
            read(moves, body.data(), body.size());
            write_pgn(output, decode(body));
            offset += length;
            ++count;
        }
        if (offset != moves_size) {
            throw std::runtime_error("unindexed bytes in moves.dat");
        }
        return count;
    } catch (const std::exception& error) {
        return std::unexpected("export after " + std::to_string(count) + " complete games: " + error.what());
    }
}

}
