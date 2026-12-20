#pragma once

#include "checksum.hpp"
#include "game/game.hpp"

#include <array>
#include <concepts>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// The files of an .ocdb folder and the ways to read, write and publish them.
namespace chesscore::detail {

inline constexpr std::string_view database_magic = "OCDBP2\r\n";
inline constexpr std::uint32_t database_version = 1;
inline constexpr std::size_t database_header_size = 28;
inline constexpr std::uint64_t index_record_size = 16;

template<std::unsigned_integral Integer>
void append_integer(std::string& bytes, Integer value)
{
    std::array<char, sizeof(Integer)> encoded;
    for (std::size_t i = 0; i < sizeof(Integer); ++i) {
        encoded[i] = static_cast<char>((static_cast<std::uint64_t>(value) >> (8 * i)) & 0xff);
    }
    bytes.append(encoded.data(), encoded.size());
}

void append_string(std::string& bytes, std::string_view value);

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

struct EventView {
    EventKind kind;
    std::uint16_t value = 0;
    std::string_view text{};
};

inline EventView read_game_event(Bytes& bytes)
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

void encode(const Game& game, std::string& body);
[[nodiscard]] Game read_game_header(Bytes& bytes);
[[nodiscard]] Game decode(std::string_view body, bool headers_only = false);

[[nodiscard]] std::ofstream create_file(const std::filesystem::path& path);
[[nodiscard]] std::ifstream open_file(const std::filesystem::path& path);
void write(std::ostream& file, std::string_view bytes);
void read(std::istream& file, char* bytes, std::size_t length);
// Flushes a closed file, so that renaming it over its target never publishes unwritten data.
void flush_file(const std::filesystem::path& path);
// Renames a file or folder, waiting a moment for a virus scanner or a finishing reader.
void rename_path(const std::filesystem::path& from, const std::filesystem::path& to);
// A path for messages. Its string() throws when the Windows code page lacks a character.
[[nodiscard]] std::string utf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path with_suffix(std::filesystem::path path, std::string_view suffix);

// Holds a lock file that Windows deletes with its owner, so a lock never survives a crash.
class FileLock {
public:
    FileLock(const std::filesystem::path& path, std::string_view busy);
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    ~FileLock();

private:
#ifdef _WIN32
    void* handle_;
#else
    int handle_;
#endif
};

class EditedGames {
public:
    explicit EditedGames(const std::filesystem::path& directory);

    [[nodiscard]] bool contains(std::uint64_t ordinal) const { return !ordinals_.empty() && ordinals_.contains(ordinal); }
    [[nodiscard]] const std::unordered_set<std::uint64_t>& ordinals() const noexcept { return ordinals_; }
    bool read_if_edited(std::uint64_t ordinal, std::string& body) const;
    static bool read_record(const std::filesystem::path& edits, std::uint64_t ordinal, std::string& body);

private:
    std::filesystem::path path_;
    std::unordered_set<std::uint64_t> ordinals_;
};

// Deletes a folder that holds nothing but the files of a database. Throws when it holds anything else.
void remove_database_files(const std::filesystem::path& directory);
// Names in a database folder that Homebase did not write.
[[nodiscard]] std::vector<std::filesystem::path> unknown_files(const std::filesystem::path& directory);

// checksums.bin: a header, the hash of games.idx, the hash of each block of moves.dat and the hash of all that.
// Those files never change after a database is published. Databases from before 0.18.0 have none until a check.
class Checksums {
public:
    static constexpr std::uint64_t block_size = 1024 * 1024;

    void add_index(std::string_view bytes) { index_.add(bytes); }
    void add_moves(std::string_view bytes);
    struct Saved {
        std::uint64_t index;
        std::vector<std::uint64_t> blocks;
    };
    // The file's contents. Call it once, after the last bytes.
    [[nodiscard]] std::string finish(std::uint64_t games);
    [[nodiscard]] static std::string encode(std::uint64_t games, std::uint64_t moves_size, const Saved& hashes);
    // Nothing when the file is missing. Throws when it is damaged or belongs to another database.
    [[nodiscard]] static std::optional<Saved> read(const std::filesystem::path& directory, std::uint64_t games, std::uint64_t moves_size);

private:
    Hash64 index_;
    Hash64 block_;
    std::vector<std::uint64_t> blocks_;
    std::uint64_t moves_size_ = 0;
};

// A database is flushed to the disk before it gets its name when it can become the only copy of its games. That takes
// as long as the disk needs to write it. A database made from a file that stays is left to the cache of Windows: after a
// power failure its checksums show whether it is complete, and it can be made again.
enum class Durability { flushed, cached };

inline constexpr std::string_view moved_aside = ".before-compaction";

class StagedDatabase {
public:
    enum class Target { absent, existing };

    StagedDatabase(std::filesystem::path destination, std::string_view suffix, Target target);
    StagedDatabase(const StagedDatabase&) = delete;
    StagedDatabase& operator=(const StagedDatabase&) = delete;
    ~StagedDatabase();

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return staging_; }
    // Renames the folder to its destination. An existing database moves aside first. check() can still refuse the
    // change by throwing, and that brings the old one back.
    void publish(const std::function<void(const std::filesystem::path& old)>& check = {});

private:
    std::filesystem::path destination_;
    std::filesystem::path staging_;
    Target target_;
    std::optional<FileLock> lock_;
    bool published_ = false;
};

class DatabaseWriter {
public:
    explicit DatabaseWriter(const std::filesystem::path& destination, Durability durability = Durability::flushed,
        std::string_view suffix = ".importing", StagedDatabase::Target target = StagedDatabase::Target::absent);

    void append(std::string_view bodies, std::span<const std::uint64_t> sizes);
    // Completes the files in the staging folder.
    void close();
    // Publishes them, after close() if needed.
    std::uint64_t finish(const std::function<void(const std::filesystem::path& old)>& check = {});

    [[nodiscard]] std::uint64_t count() const noexcept { return count_; }
    [[nodiscard]] const std::filesystem::path& staging() const noexcept { return directory_.path(); }
    [[nodiscard]] std::uint64_t size() const noexcept { return offset_ + count_ * index_record_size; }

private:
    StagedDatabase directory_;
    Durability durability_;
    std::ofstream index_;
    std::ofstream moves_;
    std::string entries_;
    Checksums checksums_;
    std::uint64_t count_ = 0;
    std::uint64_t offset_ = 0;
    bool closed_ = false;
};

class DatabaseReader {
public:
    explicit DatabaseReader(const std::filesystem::path& directory, bool read_edits = true);

    [[nodiscard]] std::uint64_t count() const noexcept { return count_; }
    [[nodiscard]] std::uint64_t moves_size() const noexcept { return moves_size_; }
    void seek(std::uint64_t game);
    void next(std::string& body);
    void finish() const;

private:
    std::pair<std::uint64_t, std::uint64_t> next_entry();

    std::ifstream index_;
    std::ifstream moves_;
    std::uint64_t count_ = 0;
    std::uint64_t moves_size_ = 0;
    std::uint64_t offset_ = 0;
    std::uint64_t ordinal_ = 0;
    std::optional<EditedGames> edits_;
};

}
