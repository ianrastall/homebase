#include "storage.hpp"

#include <algorithm>
#include <charconv>
#include <memory>
#include <thread>
#include <utility>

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

namespace chesscore::detail {

namespace fs = std::filesystem;

void append_string(std::string& bytes, std::string_view value)
{
    if (value.size() > max_game_bytes || bytes.size() + value.size() > max_game_bytes) {
        throw std::runtime_error("binary game exceeds the byte limit");
    }
    append_integer(bytes, static_cast<std::uint32_t>(value.size()));
    bytes.append(value);
}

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

Game decode(std::string_view body, bool headers_only)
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
        game.events.push_back({event.kind, event.value, 0, std::string(event.text)});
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

std::string utf8(const fs::path& path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::ofstream create_file(const fs::path& path)
{
    std::ofstream file(path, std::ios::binary | std::ios::noreplace);
    if (!file) {
        throw std::runtime_error("cannot create " + utf8(path.filename()));
    }
    file.exceptions(std::ios::failbit | std::ios::badbit);
    return file;
}

std::ifstream open_file(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("cannot open " + utf8(path.filename()));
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

void flush_file(const fs::path& path)
{
#ifdef _WIN32
    const auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, 0, nullptr);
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

void rename_path(const fs::path& from, const fs::path& to)
{
    std::error_code error;
    for (int retry = 0;; ++retry) {
        fs::rename(from, to, error);
        if (!error) return;
        if (retry == 50 || error != std::errc::permission_denied) throw fs::filesystem_error("cannot rename", from, to, error);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

fs::path with_suffix(fs::path path, std::string_view suffix)
{
    // A trailing separator would put the suffix in a file name of its own.
    if (!path.has_filename()) path = path.parent_path();
    path += suffix;
    return path;
}

FileLock::FileLock(const fs::path& path, std::string_view busy)
{
#ifdef _WIN32
    handle_ = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle_ != INVALID_HANDLE_VALUE) return;
    const auto error = GetLastError();
    if (error == ERROR_SHARING_VIOLATION) throw std::runtime_error(std::string(busy));
    throw fs::filesystem_error("cannot write here", path, std::error_code(static_cast<int>(error), std::system_category()));
#else
    handle_ = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
    if (handle_ < 0) throw std::runtime_error("cannot open " + utf8(path.filename()));
    if (flock(handle_, LOCK_EX | LOCK_NB) != 0) {
        close(handle_);
        throw std::runtime_error(std::string(busy));
    }
#endif
}

FileLock::~FileLock()
{
#ifdef _WIN32
    CloseHandle(handle_);
#else
    close(handle_);
#endif
}

EditedGames::EditedGames(const fs::path& directory) : path_(directory / "edits")
{
    std::error_code error;
    fs::directory_iterator files(path_, error);
    if (error == std::errc::no_such_file_or_directory) return;
    if (error) throw fs::filesystem_error("cannot list edited games", path_, error);
    for (const auto& file : files) {
        if (file.path().extension() != ".bin") continue;
        const auto name = utf8(file.path().stem());
        std::uint64_t ordinal = 0;
        const auto [end, parse_error] = std::from_chars(name.data(), name.data() + name.size(), ordinal);
        if (parse_error == std::errc{} && end == name.data() + name.size() && name == std::to_string(ordinal)) {
            ordinals_.insert(ordinal);
        }
    }
}

bool EditedGames::read_if_edited(std::uint64_t ordinal, std::string& body) const
{
    if (!contains(ordinal)) return false;
    if (!read_record(path_, ordinal, body)) throw std::runtime_error("an edited game disappeared during the read");
    return true;
}

    bool EditedGames::read_record(const fs::path& edits, std::uint64_t ordinal, std::string& body)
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

namespace {

// A save that a crash interrupted can leave its staged record and, outside Windows, its lock.
bool edit_file(const fs::path& name)
{
    const auto stem = utf8(name.stem());
    const auto extension = name.extension();
    return !stem.empty() && std::ranges::all_of(stem, [](char c) { return c >= '0' && c <= '9'; }) &&
        (extension == ".bin" || extension == ".pending" || extension == ".lock");
}

constexpr std::array<std::string_view, 9> database_files{"header.bin", "games.idx", "moves.dat", "checksums.bin", "checksums.pending", "checksums.lock",
    "positions.idx", "positions.pending", "positions.lock"};

}

std::vector<fs::path> unknown_files(const fs::path& directory)
{
    std::vector<fs::path> unknown;
    for (const auto& file : fs::directory_iterator(directory)) {
        const auto name = file.path().filename();
        if (file.is_symlink()) unknown.push_back(name);
        else if (file.is_directory() && name == "edits") {
            for (const auto& edit : fs::directory_iterator(file.path()))
                if (!edit.is_regular_file() || !edit_file(edit.path().filename())) unknown.push_back(name / edit.path().filename());
        } else if (!file.is_regular_file() || std::ranges::none_of(database_files, [&](auto known) { return name == known; })) {
            unknown.push_back(name);
        }
    }
    return unknown;
}

void remove_database_files(const fs::path& directory)
{
    if (const auto unknown = unknown_files(directory); !unknown.empty()) {
        throw std::runtime_error("the folder " + utf8(directory) + " contains another file: " + utf8(unknown.front()));
    }
    fs::remove_all(directory);
}

namespace {

constexpr std::string_view checksum_magic = "OCDBCS\r\n";
constexpr std::uint32_t checksum_version = 1;

}

void Checksums::add_moves(std::string_view bytes)
{
    while (!bytes.empty()) {
        const auto left = block_size - moves_size_ % block_size;
        const auto part = bytes.substr(0, static_cast<std::size_t>(std::min<std::uint64_t>(left, bytes.size())));
        block_.add(part);
        moves_size_ += part.size();
        if (moves_size_ % block_size == 0) blocks_.push_back(std::exchange(block_, Hash64{}).value());
        bytes.remove_prefix(part.size());
    }
}

std::string Checksums::finish(std::uint64_t games)
{
    if (moves_size_ % block_size != 0) blocks_.push_back(block_.value());
    return encode(games, moves_size_, {index_.value(), std::move(blocks_)});
}

std::string Checksums::encode(std::uint64_t games, std::uint64_t moves_size, const Saved& hashes)
{
    std::string bytes(checksum_magic);
    append_integer(bytes, checksum_version);
    append_integer(bytes, games);
    append_integer(bytes, moves_size);
    append_integer(bytes, hashes.index);
    for (const auto block : hashes.blocks) append_integer(bytes, block);
    append_integer(bytes, hash64(bytes));
    return bytes;
}

std::optional<Checksums::Saved> Checksums::read(const fs::path& directory, std::uint64_t games, std::uint64_t moves_size)
{
    const auto path = directory / "checksums.bin";
    if (!fs::exists(path)) return {};
    const auto blocks = moves_size / block_size + (moves_size % block_size != 0);
    const auto size = fs::file_size(path);
    std::string bytes;
    if (size == checksum_magic.size() + sizeof checksum_version + (4 + blocks) * sizeof(std::uint64_t)) {
        bytes.resize(static_cast<std::size_t>(size));
        auto file = open_file(path);
        detail::read(file, bytes.data(), bytes.size());
        Bytes fields(bytes);
        const bool matches = fields.read(checksum_magic.size()) == checksum_magic && fields.integer<std::uint32_t>() == checksum_version &&
            fields.integer<std::uint64_t>() == games && fields.integer<std::uint64_t>() == moves_size;
        Saved saved{fields.integer<std::uint64_t>(), {}};
        saved.blocks.reserve(static_cast<std::size_t>(blocks));
        for (std::uint64_t i = 0; i < blocks; ++i) saved.blocks.push_back(fields.integer<std::uint64_t>());
        const std::string_view hashed(bytes.data(), bytes.size() - sizeof(std::uint64_t));
        if (matches && fields.integer<std::uint64_t>() == hash64(hashed)) return saved;
    }
    throw std::runtime_error("checksums.bin is damaged or belongs to another database");
}

StagedDatabase::StagedDatabase(fs::path destination, std::string_view suffix, Target target)
    : destination_(std::move(destination)), staging_(with_suffix(destination_, suffix)), target_(target)
{
    if (target_ == Target::absent && fs::exists(destination_)) {
        throw std::runtime_error("destination already exists");
    }
    lock_.emplace(with_suffix(staging_, ".lock"), "another program is writing this database");
    // Nobody holds the lock, so a folder that is already here came from an interrupted job.
    if (fs::exists(staging_)) remove_database_files(staging_);
    fs::create_directory(staging_);
}

StagedDatabase::~StagedDatabase()
{
    if (!published_) {
        std::error_code cleanup_error;
        fs::remove_all(staging_, cleanup_error);
    }
}

void StagedDatabase::publish(const std::function<void(const fs::path& old)>& check)
{
    if (target_ == Target::absent) {
        if (fs::exists(destination_)) {
            throw std::runtime_error("destination already exists");
        }
        rename_path(staging_, destination_);
        published_ = true;
        return;
    }
    const auto old = with_suffix(destination_, moved_aside);
    rename_path(destination_, old);
    try {
        if (check) check(old);
        rename_path(staging_, destination_);
    } catch (...) {
        rename_path(old, destination_);
        throw;
    }
    published_ = true;
    try {
        remove_database_files(old);
    } catch (const std::exception&) {
        // The next opening of the database tries again.
    }
}

DatabaseWriter::DatabaseWriter(const fs::path& destination, Durability durability, std::string_view suffix, StagedDatabase::Target target)
    : directory_(destination, suffix, target), durability_(durability), index_(create_file(directory_.path() / "games.idx")),
      moves_(create_file(directory_.path() / "moves.dat")) {}

void DatabaseWriter::append(std::string_view bodies, std::span<const std::uint64_t> sizes)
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
    checksums_.add_index(entries_);
    checksums_.add_moves(bodies);
    count_ += sizes.size();
}

void DatabaseWriter::close()
{
    if (closed_) return;
    moves_.close();
    index_.close();
    const auto save = [this](const char* name, std::string_view bytes) {
        auto file = create_file(directory_.path() / name);
        write(file, bytes);
        file.close();
    };
    save("checksums.bin", checksums_.finish(count_));
    std::string header(database_magic);
    append_integer(header, database_version);
    append_integer(header, count_);
    append_integer(header, offset_);
    save("header.bin", header);
    if (durability_ == Durability::flushed) {
        for (const auto* name : {"moves.dat", "games.idx", "checksums.bin", "header.bin"}) flush_file(directory_.path() / name);
    }
    closed_ = true;
}

std::uint64_t DatabaseWriter::finish(const std::function<void(const fs::path& old)>& check)
{
    close();
    directory_.publish(check);
    return count_;
}

DatabaseReader::DatabaseReader(const fs::path& directory, bool read_edits)
    : index_(open_file(directory / "games.idx")), moves_(open_file(directory / "moves.dat"))
{
    auto header = open_file(directory / "header.bin");
    std::array<char, database_header_size> header_bytes;
    read(header, header_bytes.data(), header_bytes.size());
    Bytes fields(std::string_view(header_bytes.data(), header_bytes.size()));
    if (fields.read(database_magic.size()) != database_magic || fields.integer<std::uint32_t>() != database_version) {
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

void DatabaseReader::seek(std::uint64_t game)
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

void DatabaseReader::next(std::string& body)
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

void DatabaseReader::finish() const
{
    if (offset_ != moves_size_) {
        throw std::runtime_error("unindexed bytes in moves.dat");
    }
}

std::pair<std::uint64_t, std::uint64_t> DatabaseReader::next_entry()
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

}
