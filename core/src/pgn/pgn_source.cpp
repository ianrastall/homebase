#include <chesscore/pgn_source.hpp>

#include "db/ordered_jobs.hpp"
#include "db/text_order.hpp"
#include "pgn.hpp"
#include "source_tags.hpp"

#include <atomic>
#include <bit>
#include <cstring>
#include <mutex>
#include <numeric>
#include <shared_mutex>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_map>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace chesscore {
namespace {

using namespace detail;
namespace fs = std::filesystem;

constexpr std::array<std::string_view, pgn_columns> column_tags{
    "White", "WhiteElo", "Black", "BlackElo", "Result", "Date", "Round", "Event", "Site", "ECO"};
constexpr std::uint64_t scan_block = 8 * 1024 * 1024;
constexpr std::uint64_t copy_block = 8 * 1024 * 1024;
constexpr std::uint64_t maximum_game = 4 * 1024 * 1024; // For editing.
constexpr std::size_t maximum_line = 64 * 1024 * 1024;
constexpr std::string_view byte_order_mark = "\xef\xbb\xbf";

using TagIds = std::array<std::uint32_t, pgn_columns>; // Zero means that the tag is missing.

class File {
public:
    File() = default; // Empty.
    explicit File(const fs::path& path)
    {
#ifdef _WIN32
        // Others may read. Denying writes keeps the index valid while the file is open.
        handle_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) fail("cannot open the PGN file");
        LARGE_INTEGER size;
        if (!GetFileSizeEx(handle_, &size)) {
            const auto error = GetLastError();
            CloseHandle(handle_);
            SetLastError(error);
            fail("cannot read the PGN file");
        }
        size_ = static_cast<std::uint64_t>(size.QuadPart);
#else
        handle_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (handle_ < 0) fail("cannot open the PGN file");
        size_ = fs::file_size(path);
#endif
    }

    ~File()
    {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
#else
        if (handle_ >= 0) ::close(handle_);
#endif
    }

    File(const File&) = delete;
    File& operator=(const File&) = delete;

    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }

    // Appends the bytes at an offset.
    void read(std::uint64_t offset, std::uint64_t length, std::string& bytes) const
    {
        if (offset > size_ || length > size_ - offset) throw std::runtime_error("the PGN file is shorter than its index");
        const auto start = bytes.size();
        bytes.resize_and_overwrite(start + static_cast<std::size_t>(length), [&](char* data, std::size_t count) {
            for (auto done = start; done < count;) {
                const auto at = offset + (done - start);
#ifdef _WIN32
                OVERLAPPED position{};
                position.Offset = static_cast<DWORD>(at);
                position.OffsetHigh = static_cast<DWORD>(at >> 32);
                DWORD got = 0;
                const auto wanted = static_cast<DWORD>(std::min<std::size_t>(count - done, 64 * 1024 * 1024));
                if (!ReadFile(handle_, data + done, wanted, &got, &position) || got == 0) return done;
#else
                const auto got = ::pread(handle_, data + done, count - done, static_cast<off_t>(at));
                if (got <= 0) return done;
#endif
                done += static_cast<std::size_t>(got);
            }
            return count;
        });
        if (bytes.size() != start + length) fail("cannot read the PGN file");
    }

private:
    [[noreturn]] static void fail(const char* message)
    {
#ifdef _WIN32
        const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
#else
        const std::error_code error(errno, std::generic_category());
#endif
        throw std::system_error(error, message);
    }

#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int handle_ = -1;
#endif
    std::uint64_t size_ = 0;
};

// Every distinct tag value once. IDs start at 1 and never change.
class ValueTable {
public:
    ValueTable() : slots_(1024), texts_{std::string_view{}} {}

    std::uint32_t intern(std::string_view text)
    {
        if ((texts_.size() + 1) * 2 > slots_.size()) grow();
        auto& slot = find(text);
        if (slot == 0) {
            if (texts_.size() == std::numeric_limits<std::uint32_t>::max()) throw std::runtime_error("too many tag values");
            slot = static_cast<std::uint32_t>(texts_.size());
            texts_.push_back(store(text));
        }
        return slot;
    }

    // Zero when the text is not in the table.
    [[nodiscard]] std::uint32_t id(std::string_view text) const { return const_cast<ValueTable&>(*this).find(text); }
    [[nodiscard]] std::string_view operator[](std::uint32_t id) const { return texts_[id]; }
    [[nodiscard]] const std::vector<std::string_view>& texts() const { return texts_; }

private:
    std::uint32_t& find(std::string_view text)
    {
        const auto mask = slots_.size() - 1;
        for (auto i = std::hash<std::string_view>{}(text) & mask;; i = (i + 1) & mask) {
            auto& slot = slots_[i];
            if (slot == 0 || texts_[slot] == text) return slot;
        }
    }

    void grow()
    {
        std::vector<std::uint32_t> old(slots_.size() * 2);
        old.swap(slots_);
        for (const auto id : old) if (id != 0) find(texts_[id]) = id;
    }

    std::string_view store(std::string_view text)
    {
        constexpr std::size_t block = 1024 * 1024;
        if (text.size() > left_) {
            left_ = std::max(block, text.size());
            blocks_.push_back(std::make_unique_for_overwrite<char[]>(left_));
            next_ = blocks_.back().get();
        }
        std::ranges::copy(text, next_);
        const std::string_view stored(next_, text.size());
        next_ += text.size();
        left_ -= text.size();
        return stored;
    }

    std::vector<std::uint32_t> slots_;
    std::vector<std::string_view> texts_;
    std::vector<std::unique_ptr<char[]>> blocks_;
    char* next_ = nullptr;
    std::size_t left_ = 0;
};

struct Entry {
    std::uint64_t begin : 63;
    std::uint64_t tags_changed : 1; // The tag IDs differ from the file and the game has no edited text.
    TagIds tags;
};

// Grows without moving, so readers wait only for a short append.
class Entries {
public:
    [[nodiscard]] std::uint32_t size() const noexcept { return size_; }
    [[nodiscard]] Entry& operator[](std::uint32_t i) { return blocks_[i >> shift][i & mask]; }
    [[nodiscard]] const Entry& operator[](std::uint32_t i) const { return blocks_[i >> shift][i & mask]; }

    void push_back(const Entry& entry)
    {
        if (size_ == std::numeric_limits<std::uint32_t>::max()) throw std::runtime_error("too many games in one PGN file");
        if ((size_ & mask) == 0) blocks_.push_back(std::make_unique_for_overwrite<Entry[]>(mask + 1));
        (*this)[size_++] = entry;
    }

    void clear()
    {
        blocks_.clear();
        size_ = 0;
    }

private:
    static constexpr std::uint32_t shift = 14;
    static constexpr std::uint32_t mask = (1u << shift) - 1;
    std::vector<std::unique_ptr<Entry[]>> blocks_;
    std::uint32_t size_ = 0;
};

struct TextKinds {
    bool utf8 = false;
    bool windows1252 = false;
};

TextKinds text_kinds(std::string_view bytes)
{
    TextKinds kinds;
    for (std::size_t i = 0; i < bytes.size();) {
        std::uint64_t word;
        if (bytes.size() - i >= sizeof word) {
            std::memcpy(&word, bytes.data() + i, sizeof word);
            if ((word & 0x8080808080808080u) == 0) {
                i += sizeof word;
                continue;
            }
        }
        if (static_cast<unsigned char>(bytes[i]) < 0x80) {
            ++i;
            continue;
        }
        const auto width = utf8_sequence(bytes.substr(i));
        (width == 0 ? kinds.windows1252 : kinds.utf8) = true;
        i += std::max<std::size_t>(width, 1);
    }
    return kinds;
}

PgnTextKind text_kind(std::string_view bytes)
{
    const auto kinds = text_kinds(bytes);
    return kinds.windows1252 ? PgnTextKind::windows1252 : kinds.utf8 ? PgnTextKind::utf8 : PgnTextKind::ascii;
}

std::string decoded_value(std::string_view raw)
{
    return decode_text(unescaped(raw), PgnEncoding::mixed_utf8_windows1252);
}

std::string_view trimmed(std::string_view bytes)
{
    while (!bytes.empty() && (bytes.back() == '\n' || bytes.back() == '\r' || bytes.back() == ' ' || bytes.back() == '\t')) bytes.remove_suffix(1);
    return bytes;
}

// Walks file bytes as they appear in the editor: UTF-8 with single line feeds.
class DisplayedText {
public:
    explicit DisplayedText(std::string_view bytes) : bytes_(bytes) {}

    [[nodiscard]] bool done() const noexcept { return offset_ == bytes_.size(); }
    [[nodiscard]] std::size_t offset() const noexcept { return offset_; }

    // The next character.
    std::string_view next()
    {
        const auto c = static_cast<unsigned char>(bytes_[offset_]);
        if (c == '\r') {
            offset_ += bytes_.substr(offset_).starts_with("\r\n") ? 2 : 1;
            return "\n";
        }
        // A file can mix encodings even within a game, as the importer allows.
        if (const auto width = utf8_sequence(bytes_.substr(offset_))) {
            const auto text = bytes_.substr(offset_, width);
            offset_ += width;
            return text;
        }
        converted_ = decode_text(std::string(1, bytes_[offset_++]), PgnEncoding::mixed_utf8_windows1252);
        return converted_;
    }

private:
    std::string_view bytes_;
    std::size_t offset_ = 0;
    std::string converted_;
};

std::string displayed(std::string_view bytes)
{
    std::string text;
    text.reserve(bytes.size());
    for (DisplayedText walk(bytes); !walk.done();) text += walk.next();
    return text;
}

// The file offset of a position in the displayed text.
std::size_t file_offset(std::string_view bytes, std::size_t position)
{
    DisplayedText walk(bytes);
    for (std::size_t seen = 0; seen < position && !walk.done();) seen += walk.next().size();
    return walk.offset();
}

// Returns nothing when a character does not exist in Windows-1252.
std::optional<std::string> windows1252(std::string_view text)
{
    const auto& extensions = windows1252_extensions();
    std::string bytes;
    bytes.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const auto width = utf8_sequence(text.substr(i));
        const auto first = static_cast<unsigned char>(text[i]);
        if (width <= 1) {
            bytes += text[i++];
            continue;
        }
        unsigned code = first & (0x7fu >> width);
        for (std::size_t k = 1; k < width; ++k) code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3f);
        i += width;
        if (code >= 0xa0 && code <= 0xff) {
            bytes += static_cast<char>(code);
        } else if (const auto found = std::ranges::find(extensions, code); found != extensions.end()) {
            bytes += static_cast<char>(0x80 + (found - extensions.begin()));
        } else {
            return std::nullopt;
        }
    }
    return bytes;
}

std::string with_line_breaks(std::string_view text, std::string_view line_break)
{
    if (line_break == "\n") return std::string(text);
    std::string bytes;
    bytes.reserve(text.size() + 16);
    for (const char c : text) {
        if (c == '\n') bytes += line_break;
        else bytes += c;
    }
    return bytes;
}

struct Found {
    std::uint64_t begin;
    TagIds tags;
};

struct ScanPart {
    ValueTable values;
    std::vector<Found> games;
    std::uint64_t end = 0;
    bool utf8 = false;
    bool windows1252 = false;
};

// Collects the games and tags of lines given in order.
class GameCollector {
public:
    explicit GameCollector(ScanPart& part) : part_(part) {}

    // `certain` marks an Event tag after an empty line, which begins a game even inside an unclosed comment.
    void line(std::string_view text, std::uint64_t offset, bool certain)
    {
        if (certain) {
            scanner_.reset();
            open_ = false;
        }
        const bool before = scanner_.moves_seen();
        const bool inside = scanner_.in_comment();
        const auto kind = scanner_.next(text);
        if (kind == LineScanner::Line::blank && !open_) return;
        const bool tags = kind == LineScanner::Line::tags;
        if (!open_ || (tags && before && !inside)) {
            part_.games.push_back({offset, {}});
            open_ = true;
        }
        if (!tags) return;
        RawTag tag;
        for (std::size_t at = 0; read_tag(text, at, tag);) {
            const auto found = std::ranges::find(column_tags, tag.name);
            if (found == column_tags.end()) continue;
            auto& id = part_.games.back().tags[static_cast<std::size_t>(found - column_tags.begin())];
            if (id != 0) continue; // The first of several tags counts, as in the importer.
            const bool plain = std::ranges::none_of(tag.value, [](char c) { return c == '\\' || static_cast<unsigned char>(c) >= 0x80; });
            id = plain ? part_.values.intern(tag.value) : part_.values.intern(decoded_value(tag.value));
        }
    }

    [[nodiscard]] bool clean() const { return !scanner_.in_comment() && scanner_.moves_seen(); }

private:
    ScanPart& part_;
    LineScanner scanner_;
    bool open_ = false;
};

constexpr std::string_view event_tag = "[Event \"";

// The first Event tag after an empty line, at or after `from`. Such a tag begins a game whatever comes before it,
// so workers can start there and still divide the file exactly as one pass over it would.
std::size_t certain_start(std::string_view text, std::size_t from)
{
    for (auto at = text.find(event_tag, from); at != std::string_view::npos; at = text.find(event_tag, at + 1)) {
        const auto before = text.substr(0, at);
        if (before.ends_with("\n\n") || before.ends_with("\n\r\n")) return at;
    }
    return std::string_view::npos;
}

ScanPart scan_part(const File& file, std::uint64_t first, std::uint64_t last, std::stop_token stop)
{
    ScanPart part;
    GameCollector games(part);
    std::string buffer;
    const auto lead = std::min<std::uint64_t>(first, 3);
    auto base = first - lead; // The file offset of the buffer.
    auto read = last;
    file.read(base, read - base, buffer);
    std::size_t at = static_cast<std::size_t>(lead);
    if (first == 0) {
        if (buffer.starts_with(byte_order_mark)) at = byte_order_mark.size();
    } else {
        // A certain start needs its tag whole. One that the block cuts is completed here.
        const auto extra = std::min<std::uint64_t>(event_tag.size(), file.size() - read);
        file.read(read, extra, buffer);
        at = certain_start(buffer, at);
        if (at == std::string_view::npos || base + at >= last) return part; // The part before covers this block.
        read += extra;
    }
    const auto validate = [&part](std::string_view bytes) {
        // A sequence that a block cuts is judged with its neighbor, so ignore an incomplete end.
        auto end = bytes.size();
        for (int i = 0; i < 4 && end > 0 && static_cast<unsigned char>(bytes[end - 1]) >= 0x80; ++i) --end;
        const auto kinds = text_kinds(bytes.substr(0, end));
        part.utf8 = part.utf8 || kinds.utf8;
        part.windows1252 = part.windows1252 || kinds.windows1252;
    };
    validate(std::string_view(buffer).substr(at));

    int empty_lines = 0; // Whether the line before was empty.
    if (first != 0) empty_lines = 1;
    while (true) {
        const std::string_view text(buffer);
        while (at < text.size()) {
            const auto* found = static_cast<const char*>(std::memchr(text.data() + at, '\n', text.size() - at));
            const auto end = found ? static_cast<std::size_t>(found - text.data()) + 1 : text.size();
            if (!found && read < file.size()) break;
            const auto line = text.substr(at, end - at);
            const bool certain = empty_lines != 0 && line.starts_with(event_tag);
            if (certain && base + at >= last) {
                part.end = base + at;
                return part;
            }
            games.line(line, base + at, certain);
            empty_lines = line == "\n" || line == "\r\n";
            at = end;
        }
        if (read == file.size()) {
            part.end = read;
            return part;
        }
        if (stop.stop_requested()) throw std::runtime_error("cancelled");
        if (buffer.size() - at > maximum_line) throw std::runtime_error("this is not a PGN file: a line is longer than 64 MB");
        buffer.erase(0, at);
        base += at;
        at = 0;
        const auto more = std::min<std::uint64_t>(256 * 1024, file.size() - read);
        const auto kept = buffer.size();
        file.read(read, more, buffer);
        read += more;
        auto from = kept;
        while (from > 0 && kept - from < 4 && static_cast<unsigned char>(buffer[from - 1]) >= 0x80) --from;
        validate(std::string_view(buffer).substr(from));
    }
}

void flush_to_disk(const fs::path& path)
{
#ifdef _WIN32
    const auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot finish writing the file");
    const bool flushed = FlushFileBuffers(handle) != 0;
    CloseHandle(handle);
    if (!flushed) throw std::runtime_error("cannot finish writing the file");
#else
    const int handle = ::open(path.c_str(), O_WRONLY);
    const bool flushed = handle >= 0 && ::fsync(handle) == 0;
    if (handle >= 0) ::close(handle);
    if (!flushed) throw std::runtime_error("cannot finish writing the file");
#endif
}

}

std::string pgn_display_text(std::string_view bytes) { return displayed(bytes); }
std::string_view pgn_column_tag(PgnColumn column) { return column_tags.at(static_cast<std::size_t>(column)); }

struct PgnSource::Data {
    struct ValueChange {
        std::uint32_t from;
        std::uint32_t to;
        std::vector<std::pair<std::uint32_t, std::uint8_t>> games; // With the column.
    };

    mutable std::shared_mutex mutex;
    fs::path path;
    std::shared_ptr<const File> file;
    // Lists read the texts without the lock, so a new scan starts a new table.
    std::shared_ptr<ValueTable> values = std::make_shared<ValueTable>();
    Entries games;
    std::uint64_t scanned = 0;
    bool complete = false;
    bool utf8 = false;
    bool windows1252 = false;
    std::unordered_map<std::uint32_t, std::string> edits;
    std::uint32_t tags_changed = 0;
    std::vector<ValueChange> changes;

    // The functions below need the lock.

    [[nodiscard]] std::uint64_t end(std::uint32_t game) const { return game + 1 < games.size() ? games[game + 1].begin : scanned; }

    void mark(Entry& entry, bool changed)
    {
        if (entry.tags_changed == changed) return;
        entry.tags_changed = changed;
        if (changed) ++tags_changed;
        else --tags_changed;
    }

    [[nodiscard]] TagIds tag_ids(std::string_view bytes)
    {
        TagIds ids{};
        for_each_tag(bytes, [&](const RawTag& tag) {
            const auto found = std::ranges::find(column_tags, tag.name);
            if (found == column_tags.end()) return;
            auto& id = ids[static_cast<std::size_t>(found - column_tags.begin())];
            if (id == 0) id = values->intern(decoded_value(tag.value));
        });
        return ids;
    }

    [[nodiscard]] PgnTextKind encoding(std::string_view bytes) const
    {
        const auto kind = text_kind(bytes);
        return kind == PgnTextKind::ascii && windows1252 && !utf8 ? PgnTextKind::windows1252 : kind;
    }
};

namespace {

// Replaces bytes [begin, end) with UTF-8 text in the game's encoding. Text that Windows-1252 cannot hold turns the
// whole game into UTF-8.
std::string replaced(std::string_view bytes, std::size_t begin, std::size_t end, std::string_view text, PgnTextKind kind)
{
    const auto line_break = bytes.contains("\r\n") ? "\r\n" : "\n";
    auto inserted = with_line_breaks(text, line_break);
    if (kind == PgnTextKind::windows1252) {
        auto legacy = windows1252(inserted);
        if (!legacy) {
            const auto utf8 = [](std::string_view part) { return decode_text(std::string(part), PgnEncoding::mixed_utf8_windows1252); };
            return utf8(bytes.substr(0, begin)) + inserted + utf8(bytes.substr(end));
        }
        inserted = std::move(*legacy);
    }
    std::string result(bytes.substr(0, begin));
    result += inserted;
    result += bytes.substr(end);
    return result;
}

// Writes tag values into a game's bytes where they differ.
std::string with_tags(std::string bytes, const std::array<std::optional<std::string>, pgn_columns>& tags, PgnTextKind kind)
{
    for (std::size_t column = 0; column < pgn_columns; ++column) {
        if (!tags[column]) continue;
        const auto& value = *tags[column];
        std::optional<SourceSpan> span;
        bool same = false;
        for_each_tag(bytes, [&](const RawTag& tag) {
            if (span || tag.name != column_tags[column]) return;
            span = tag.value_span;
            same = decoded_value(tag.value) == value;
        });
        if (same) continue;
        if (span) {
            bytes = replaced(bytes, span->begin, span->end, escaped(value), kind);
        } else {
            const auto place = tag_place(bytes, column_tags[column]);
            const auto pair = "[" + std::string(column_tags[column]) + " \"" + escaped(value) + "\"]";
            bytes = replaced(bytes, place.offset, place.offset, place.after ? "\n" + pair : pair + "\n", kind);
        }
    }
    return bytes;
}

std::array<std::optional<std::string>, pgn_columns> tag_texts(const ValueTable& values, const TagIds& ids)
{
    std::array<std::optional<std::string>, pgn_columns> texts;
    for (std::size_t i = 0; i < pgn_columns; ++i) if (ids[i] != 0) texts[i] = std::string(values[ids[i]]);
    return texts;
}

}

PgnSource::PgnSource(std::unique_ptr<Data> data) : data_(std::move(data)) {}
PgnSource::~PgnSource() = default;

std::expected<std::shared_ptr<PgnSource>, std::string> PgnSource::open(const fs::path& path)
{
    try {
        auto data = std::make_unique<Data>();
        data->path = path;
        data->file = std::make_shared<const File>(path);
        return std::shared_ptr<PgnSource>(new PgnSource(std::move(data)));
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<void, std::string> PgnSource::scan(std::stop_token stop, const Observer& observer)
{
    try {
        std::shared_ptr<const File> file;
        {
            const std::unique_lock lock(data_->mutex);
            file = data_->file;
            data_->games.clear();
            data_->values = std::make_shared<ValueTable>();
            data_->edits.clear();
            data_->changes.clear();
            data_->tags_changed = 0;
            data_->scanned = 0;
            data_->complete = data_->utf8 = data_->windows1252 = false;
        }
        std::stop_source internal_stop;
        std::stop_callback forward_stop(stop, [&internal_stop] { internal_stop.request_stop(); });
        std::vector<std::uint32_t> ids;
        OrderedJobs<ScanPart> jobs([&](ScanPart&& part) {
            if (part.end == 0) return;
            {
                const std::unique_lock lock(data_->mutex);
                const auto& texts = part.values.texts();
                ids.resize(texts.size());
                for (std::uint32_t i = 1; i < texts.size(); ++i) ids[i] = data_->values->intern(texts[i]);
                for (const auto& game : part.games) {
                    Entry entry{game.begin, 0, {}};
                    for (std::size_t i = 0; i < pgn_columns; ++i) entry.tags[i] = game.tags[i] == 0 ? 0 : ids[game.tags[i]];
                    data_->games.push_back(entry);
                }
                data_->scanned = part.end;
                data_->utf8 = data_->utf8 || part.utf8;
                data_->windows1252 = data_->windows1252 || part.windows1252;
            }
            if (observer) observer(part.end, file->size());
        });
        try {
            for (std::uint64_t first = 0; first < file->size(); first += scan_block) {
                if (stop.stop_requested()) throw std::runtime_error("cancelled");
                jobs.submit([file, first, last = std::min(first + scan_block, file->size()), work_stop = internal_stop.get_token()] {
                    return scan_part(*file, first, last, work_stop);
                });
            }
            jobs.finish();
        } catch (...) {
            internal_stop.request_stop();
            throw;
        }
        const std::unique_lock lock(data_->mutex);
        data_->scanned = file->size();
        data_->complete = true;
        return {};
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

PgnSourceStatus PgnSource::status() const
{
    const std::shared_lock lock(data_->mutex);
    return {data_->file->size(), data_->scanned, data_->games.size(),
        data_->tags_changed + static_cast<std::uint32_t>(data_->edits.size()), data_->complete, data_->utf8, data_->windows1252};
}

fs::path PgnSource::path() const
{
    const std::shared_lock lock(data_->mutex);
    return data_->path;
}

std::string PgnSource::value(std::uint32_t game, PgnColumn column) const
{
    const std::shared_lock lock(data_->mutex);
    if (game >= data_->games.size()) return {};
    return std::string((*data_->values)[data_->games[game].tags[static_cast<std::size_t>(column)]]);
}

bool PgnSource::modified(std::uint32_t game) const
{
    const std::shared_lock lock(data_->mutex);
    return game < data_->games.size() && (data_->games[game].tags_changed || data_->edits.contains(game));
}

std::expected<PgnSourceGame, std::string> PgnSource::read(std::uint32_t game) const
{
    try {
        std::shared_ptr<const File> file;
        std::uint64_t begin = 0;
        std::uint64_t end = 0;
        std::optional<std::string> edited;
        std::array<std::optional<std::string>, pgn_columns> tags;
        bool tags_changed = false;
        {
            const std::shared_lock lock(data_->mutex);
            if (game >= data_->games.size()) throw std::runtime_error("the game is not indexed yet");
            file = data_->file;
            begin = data_->games[game].begin;
            end = data_->end(game);
            if (const auto found = data_->edits.find(game); found != data_->edits.end()) edited = found->second;
            tags_changed = data_->games[game].tags_changed;
            if (tags_changed) tags = tag_texts(*data_->values, data_->games[game].tags);
        }
        if (end - begin > maximum_game) throw std::runtime_error("this game is larger than 4 MB and cannot be edited here");
        PgnSourceGame opened;
        file->read(begin, end - begin, opened.file);
        opened.file.resize(trimmed(opened.file).size());
        const std::shared_lock lock(data_->mutex);
        opened.bytes = edited ? std::move(*edited)
            : tags_changed ? with_tags(opened.file, tags, data_->encoding(opened.file)) : opened.file;
        opened.kind = data_->encoding(opened.bytes);
        opened.text = displayed(opened.bytes);
        return opened;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

void PgnSource::edit(std::uint32_t game, PgnSourceGame& opened, std::string_view text)
{
    if (text == opened.text) return;
    // Replace only what differs, at character boundaries.
    const auto continues = [](std::string_view bytes, std::size_t at) { return at < bytes.size() && (static_cast<unsigned char>(bytes[at]) & 0xc0) == 0x80; };
    const std::string_view old(opened.text);
    const auto shorter = std::min(old.size(), text.size());
    auto prefix = static_cast<std::size_t>(std::mismatch(old.begin(), old.begin() + static_cast<std::ptrdiff_t>(shorter), text.begin()).first - old.begin());
    while (prefix > 0 && (continues(old, prefix) || continues(text, prefix))) --prefix;
    std::size_t suffix = 0;
    while (suffix < shorter - prefix && old[old.size() - 1 - suffix] == text[text.size() - 1 - suffix]) ++suffix;
    while (suffix > 0 && (continues(old, old.size() - suffix) || continues(text, text.size() - suffix))) --suffix;

    const auto begin = file_offset(opened.bytes, prefix);
    const auto end = file_offset(opened.bytes, old.size() - suffix);
    auto bytes = replaced(opened.bytes, begin, end, text.substr(prefix, text.size() - prefix - suffix), opened.kind);

    const std::unique_lock lock(data_->mutex);
    if (game >= data_->games.size()) return;
    auto& entry = data_->games[game];
    // Undoing to the saved text can meet a different encoding, so compare what the editor shows as well.
    if (bytes != opened.file && displayed(opened.file) == text) bytes = opened.file;
    entry.tags = data_->tag_ids(bytes);
    data_->mark(entry, false);
    const auto kept = trimmed(bytes);
    if (kept == trimmed(opened.file)) data_->edits.erase(game);
    else data_->edits[game] = std::string(kept);
    opened.kind = data_->encoding(bytes);
    opened.bytes = std::move(bytes);
    opened.text = text;
}

std::expected<std::uint32_t, std::string> PgnSource::change_value(std::span<const PgnColumn> columns,
    const std::optional<std::string>& from, const std::string& to, std::stop_token stop)
{
    try {
        if (to.find_first_of("\r\n") != std::string::npos) throw std::runtime_error("a tag value must be on one line");
        for (const auto column : columns)
            if (column == PgnColumn::result) throw std::runtime_error("results can only be changed one game at a time");
        if (from && *from == to) return 0;
        const std::unique_lock lock(data_->mutex);
        if (!data_->complete) throw std::runtime_error("the file is still being indexed");
        Data::ValueChange change{from ? data_->values->id(*from) : 0, data_->values->intern(to), {}};
        if (from && change.from == 0) return 0;
        for (std::uint32_t game = 0; game < data_->games.size(); ++game) {
            if ((game & 65535) == 0 && stop.stop_requested()) throw std::runtime_error("cancelled");
            for (const auto column : columns)
                if (data_->games[game].tags[static_cast<std::size_t>(column)] == change.from)
                    change.games.emplace_back(game, static_cast<std::uint8_t>(column));
        }
        std::uint32_t changed = 0;
        auto last = std::numeric_limits<std::uint32_t>::max();
        for (const auto& [game, column] : change.games) {
            auto& entry = data_->games[game];
            entry.tags[column] = change.to;
            if (game != last) ++changed;
            last = game;
            if (const auto edited = data_->edits.find(game); edited != data_->edits.end()) {
                if (!edited->second.empty())
                    edited->second = with_tags(edited->second, tag_texts(*data_->values, entry.tags), data_->encoding(edited->second));
            } else {
                data_->mark(entry, true);
            }
        }
        if (changed != 0) data_->changes.push_back(std::move(change));
        return changed;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::uint32_t PgnSource::undo_change()
{
    const std::unique_lock lock(data_->mutex);
    if (data_->changes.empty()) return 0;
    const auto change = std::move(data_->changes.back());
    data_->changes.pop_back();
    std::uint32_t changed = 0;
    auto last = std::numeric_limits<std::uint32_t>::max();
    for (const auto& [game, column] : change.games) {
        auto& entry = data_->games[game];
        if (entry.tags[column] != change.to) continue;
        const auto edited = data_->edits.find(game);
        // An edited game keeps a tag that it did not have before.
        if (edited != data_->edits.end() && change.from == 0) continue;
        entry.tags[column] = change.from;
        if (game != last) ++changed;
        last = game;
        if (edited != data_->edits.end())
            edited->second = with_tags(edited->second, tag_texts(*data_->values, entry.tags), data_->encoding(edited->second));
        else
            data_->mark(entry, false);
    }
    // Games in earlier changes still differ from the file.
    for (const auto& earlier : data_->changes)
        for (const auto& [game, column] : earlier.games)
            if (!data_->edits.contains(game) && data_->games[game].tags[column] == earlier.to) data_->mark(data_->games[game], true);
    return changed;
}

bool PgnSource::can_undo_change() const
{
    const std::shared_lock lock(data_->mutex);
    return !data_->changes.empty();
}

namespace {

// Places every used value in natural order. Missing and empty values come last.
std::vector<std::uint32_t> value_ranks(const std::vector<std::string_view>& texts, const std::vector<std::uint32_t>& used, std::stop_token stop)
{
    std::vector<std::string_view> compared{std::string_view{}};
    compared.reserve(used.size() + 1);
    for (const auto id : used) compared.push_back(texts[id]);
    std::vector<std::uint32_t> order(used.size());
    std::iota(order.begin(), order.end(), 1u);
#ifdef _WIN32
    const auto keys = windows_sort_keys(compared, stop);
#else
    const std::vector<std::string> keys;
#endif
    std::ranges::sort(order, [&](std::uint32_t left, std::uint32_t right) {
        if (!keys.empty()) return std::tie(keys[left], compared[left]) < std::tie(keys[right], compared[right]);
        if (natural_less(compared[left], compared[right])) return true;
        return !natural_less(compared[right], compared[left]) && compared[left] < compared[right];
    });
    std::vector<std::uint32_t> ranks(texts.size(), std::numeric_limits<std::uint32_t>::max());
    for (std::uint32_t i = 0; i < order.size(); ++i)
        if (!compared[order[i]].empty()) ranks[used[order[i] - 1]] = i;
    return ranks;
}

}

std::expected<std::vector<PgnValue>, std::string> PgnSource::values(std::span<const PgnColumn> columns, std::stop_token stop) const
{
    try {
        std::shared_ptr<const ValueTable> table; // Keeps the texts.
        std::vector<std::string_view> texts;
        std::vector<std::uint32_t> counts;
        {
            const std::shared_lock lock(data_->mutex);
            table = data_->values;
            texts = data_->values->texts();
            counts.resize(texts.size());
            for (std::uint32_t game = 0; game < data_->games.size(); ++game) {
                if ((game & 65535) == 0 && stop.stop_requested()) throw std::runtime_error("cancelled");
                for (const auto column : columns) ++counts[data_->games[game].tags[static_cast<std::size_t>(column)]];
            }
        }
        std::vector<std::uint32_t> used;
        for (std::uint32_t id = 1; id < counts.size(); ++id) if (counts[id] != 0) used.push_back(id);
        const auto ranks = value_ranks(texts, used, stop);
        std::ranges::sort(used, {}, [&ranks](std::uint32_t id) { return ranks[id]; });
        std::vector<PgnValue> values;
        values.reserve(used.size());
        for (const auto id : used) values.push_back({std::string(texts[id]), counts[id]});
        return values;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<std::vector<std::uint32_t>, std::string> PgnSource::list(const PgnListRequest& request, std::stop_token stop) const
{
    try {
        std::shared_ptr<const ValueTable> table; // Keeps the texts.
        std::vector<std::string_view> texts;
        std::uint32_t exact = 0;
        std::uint32_t total = 0;
        {
            const std::shared_lock lock(data_->mutex);
            table = data_->values;
            texts = data_->values->texts();
            if (request.value) exact = data_->values->id(*request.value);
            total = data_->games.size();
        }
        std::vector<std::vector<char>> words;
        for (std::size_t at = 0; at < request.text.size();) {
            const auto begin = request.text.find_first_not_of(' ', at);
            if (begin == std::string::npos) break;
            at = std::min(request.text.find(' ', begin), request.text.size());
            auto& matched = words.emplace_back(texts.size());
            // Values are matched once each, in parallel, so a filter costs the same for one game or a thousand.
            std::vector<std::future<void>> jobs;
            const auto slices = std::clamp<std::size_t>(texts.size() / 16384, 1, worker_count());
            for (std::size_t slice = 0; slice < slices; ++slice)
                jobs.push_back(std::async(std::launch::async, [&, slice, word = std::string_view(request.text).substr(begin, at - begin)] {
                    TextFilter filter(word);
                    for (auto i = std::max<std::size_t>(1, texts.size() * slice / slices); i < texts.size() * (slice + 1) / slices; ++i)
                        matched[i] = filter.matches(texts[i]);
                }));
            for (auto& job : jobs) job.get();
        }

        std::vector<std::uint32_t> rows;
        std::vector<std::uint32_t> keys; // The sorted column's value for each row.
        const auto candidates = request.games ? static_cast<std::uint32_t>(request.games->size()) : total;
        const auto sort = request.sort ? static_cast<std::size_t>(*request.sort) : 0;
        for (std::uint32_t next = 0; next < candidates;) {
            if (stop.stop_requested()) throw std::runtime_error("cancelled");
            const std::shared_lock lock(data_->mutex);
            for (const auto end = std::min(candidates, next + 65536); next < end; ++next) {
                const auto game = request.games ? (*request.games)[next] : next;
                if (game >= data_->games.size()) continue;
                const auto& tags = data_->games[game].tags;
                if (request.value && (exact == 0 || std::ranges::none_of(request.columns,
                        [&](PgnColumn column) { return tags[static_cast<std::size_t>(column)] == exact; }))) continue;
                if (!std::ranges::all_of(words, [&](const auto& matched) {
                        return std::ranges::any_of(tags, [&](std::uint32_t id) { return id < matched.size() && matched[id]; });
                    })) continue;
                rows.push_back(game);
                // A value added since the snapshot sorts last until the next request.
                if (request.sort) keys.push_back(tags[sort] < texts.size() ? tags[sort] : 0);
            }
        }
        if (!request.sort) return rows;

        std::vector<char> seen(texts.size());
        std::vector<std::uint32_t> used;
        for (const auto id : keys)
            if (id != 0 && !seen[id]) {
                seen[id] = 1;
                used.push_back(id);
            }
        const auto ranks = value_ranks(texts, used, stop);
        // A counting sort keeps equal games in file order.
        const auto slots = used.size() + 1;
        const auto slot = [&](std::uint32_t id) -> std::size_t {
            const auto rank = ranks[id];
            if (rank == std::numeric_limits<std::uint32_t>::max()) return slots - 1;
            return request.descending ? slots - 2 - rank : rank;
        };
        std::vector<std::uint32_t> places(slots + 1);
        for (const auto id : keys) ++places[slot(id) + 1];
        std::partial_sum(places.begin(), places.end(), places.begin());
        std::vector<std::uint32_t> sorted(rows.size());
        for (std::size_t i = 0; i < rows.size(); ++i) sorted[places[slot(keys[i])]++] = rows[i];
        return sorted;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

namespace {

// A run of games that are read together.
struct GameRun {
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    std::uint64_t begin = 0;
    std::uint64_t end = 0;
};

}

std::expected<std::vector<PgnGameProblem>, std::string> PgnSource::check(std::stop_token stop, const Observer& observer) const
{
    try {
        std::shared_ptr<const File> file;
        std::uint32_t total = 0;
        {
            const std::shared_lock lock(data_->mutex);
            if (!data_->complete) throw std::runtime_error("the file is still being indexed");
            file = data_->file;
            total = data_->games.size();
        }
        struct Part {
            std::vector<PgnGameProblem> problems;
            std::uint32_t last = 0;
        };
        std::vector<PgnGameProblem> problems;
        std::stop_source internal_stop;
        std::stop_callback forward_stop(stop, [&internal_stop] { internal_stop.request_stop(); });
        OrderedJobs<Part> jobs([&](Part&& part) {
            std::ranges::move(part.problems, std::back_inserter(problems));
            if (observer) observer(part.last, total);
        });
        try {
            for (std::uint32_t first = 0; first < total;) {
                if (stop.stop_requested()) throw std::runtime_error("cancelled");
                auto last = first;
                std::uint64_t begin = 0;
                std::vector<std::uint64_t> ends;
                {
                    const std::shared_lock lock(data_->mutex);
                    begin = data_->games[first].begin;
                    while (last < total && (last == first || data_->end(last) - begin <= 2 * 1024 * 1024)) ends.push_back(data_->end(last++));
                }
                jobs.submit([this, file, first, begin, ends = std::move(ends), work_stop = internal_stop.get_token()] {
                    Part part;
                    std::string bytes;
                    file->read(begin, ends.back() - begin, bytes);
                    auto at = begin;
                    for (std::uint32_t i = 0; i < ends.size(); ++i) {
                        if ((i & 63) == 0 && work_stop.stop_requested()) throw std::runtime_error("cancelled");
                        const auto game = first + i;
                        std::string_view text = std::string_view(bytes).substr(static_cast<std::size_t>(at - begin), static_cast<std::size_t>(ends[i] - at));
                        at = ends[i];
                        std::string edited;
                        if (modified(game)) {
                            auto opened = read(game);
                            if (!opened) throw std::runtime_error(opened.error());
                            edited = std::move(opened->bytes);
                            text = edited;
                            if (edited.empty()) continue; // Deleted.
                        }
                        try {
                            PgnReader reader(text, PgnEncoding::mixed_utf8_windows1252, false, true);
                            auto parsed = reader.next();
                            if (!parsed) throw std::runtime_error("the game is empty");
                            if (reader.offset() != text.size()) throw std::runtime_error("text after the end of the game");
                            resolve_moves(*parsed);
                        } catch (const std::exception& error) {
                            part.problems.push_back({game, error.what()});
                        }
                    }
                    part.last = first + static_cast<std::uint32_t>(ends.size());
                    return part;
                });
                first = last;
            }
            jobs.finish();
        } catch (...) {
            internal_stop.request_stop();
            throw;
        }
        return problems;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<bool, std::string> PgnSource::save(const fs::path& destination, std::stop_token stop, const Observer& observer)
{
    fs::path staging;
    const auto remove_staging = [&staging] {
        std::error_code ignored;
        if (!staging.empty()) fs::remove(staging, ignored);
    };
    try {
        std::shared_ptr<const File> file;
        std::uint32_t total = 0;
        {
            const std::shared_lock lock(data_->mutex);
            if (!data_->complete) throw std::runtime_error("the file is still being indexed");
            file = data_->file;
            total = data_->games.size();
        }
        const auto folder = destination.has_parent_path() ? destination.parent_path() : fs::path(".");
        std::error_code space_error;
        const auto space = fs::space(folder, space_error);
        if (!space_error && space.available < file->size()) throw std::runtime_error("there is not enough free space to write the new file");

        auto name = destination.filename();
        name += ".homebase-save";
        staging = folder / name;
        // An interrupted save left it. While another save is writing it, Windows refuses to delete it.
        if (std::error_code left; fs::remove(staging, left), left) {
            staging.clear();
            throw std::system_error(left, "another save of this file is running, or its unfinished copy cannot be deleted");
        }
#ifdef _WIN32
        const auto output = CreateFileW(staging.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (output == INVALID_HANDLE_VALUE) {
            staging.clear();
            throw std::system_error(std::error_code(static_cast<int>(GetLastError()), std::system_category()), "cannot write in this folder");
        }
        const auto close = [](HANDLE handle) { CloseHandle(handle); };
        std::unique_ptr<void, decltype(close)> output_owner(output, close);
        const auto write = [output](std::string_view bytes) {
            while (!bytes.empty()) {
                DWORD written = 0;
                const auto wanted = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 64 * 1024 * 1024));
                if (!WriteFile(output, bytes.data(), wanted, &written, nullptr) || written == 0)
                    throw std::system_error(std::error_code(static_cast<int>(GetLastError()), std::system_category()), "cannot write the file");
                bytes.remove_prefix(written);
            }
        };
#else
        const int output = ::open(staging.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (output < 0) {
            staging.clear();
            throw std::runtime_error("cannot write in this folder");
        }
        const auto close = [](const int* handle) { ::close(*handle); };
        std::unique_ptr<const int, decltype(close)> output_owner(&output, close);
        const auto write = [output](std::string_view bytes) {
            while (!bytes.empty()) {
                const auto written = ::write(output, bytes.data(), bytes.size());
                if (written <= 0) throw std::runtime_error("cannot write the file");
                bytes.remove_prefix(static_cast<std::size_t>(written));
            }
        };
#endif

        std::vector<std::uint64_t> begins;
        begins.reserve(total);
        bool rescan = false;
        std::uint64_t written = 0;
        std::string bytes;
        std::string assembled;
        std::vector<std::uint64_t> ends;
        const auto preamble = total == 0 ? file->size() : [&] {
            const std::shared_lock lock(data_->mutex);
            return static_cast<std::uint64_t>(data_->games[0].begin);
        }();
        file->read(0, preamble, bytes);
        write(bytes);
        written += preamble;
        for (GameRun run; run.first < total; run.first = run.last) {
            if (stop.stop_requested()) throw std::runtime_error("cancelled");
            ends.clear();
            std::vector<std::uint32_t> changed;
            {
                const std::shared_lock lock(data_->mutex);
                run.begin = data_->games[run.first].begin;
                for (run.last = run.first; run.last < total; ++run.last) {
                    run.end = data_->end(run.last);
                    if (run.last != run.first && run.end - run.begin > copy_block) break;
                    ends.push_back(run.end);
                    if (data_->games[run.last].tags_changed || data_->edits.contains(run.last)) changed.push_back(run.last);
                }
                run.end = ends.back();
            }
            bytes.clear();
            file->read(run.begin, run.end - run.begin, bytes);
            if (changed.empty()) {
                begins.push_back(written);
                for (std::size_t i = 0; i + 1 < ends.size(); ++i) begins.push_back(written + (ends[i] - run.begin));
                write(bytes);
                written += bytes.size();
            } else {
                assembled.clear();
                auto next = changed.begin();
                auto at = run.begin;
                for (std::uint32_t i = 0; i < ends.size(); ++i) {
                    const auto game = run.first + i;
                    const auto original = std::string_view(bytes).substr(static_cast<std::size_t>(at - run.begin), static_cast<std::size_t>(ends[i] - at));
                    at = ends[i];
                    begins.push_back(written + assembled.size());
                    if (next == changed.end() || *next != game) {
                        assembled += original;
                        continue;
                    }
                    ++next;
                    const auto body = trimmed(original);
                    const std::shared_lock lock(data_->mutex);
                    const auto edited = data_->edits.find(game);
                    if (edited == data_->edits.end()) {
                        const auto& entry = data_->games[game];
                        assembled += with_tags(std::string(body), tag_texts(*data_->values, entry.tags), data_->encoding(body));
                    } else if (edited->second.empty()) {
                        rescan = true; // Deleted, with the blank lines after it.
                        continue;
                    } else {
                        // Index the edited text alone. Anything but one closed game can change how its neighbors divide.
                        ScanPart part;
                        GameCollector collector(part);
                        const std::string_view text(edited->second);
                        bool empty = false;
                        for (std::size_t at_line = 0; at_line < text.size();) {
                            const auto end = std::min(text.find('\n', at_line), text.size() - 1) + 1;
                            const auto line = text.substr(at_line, end - at_line);
                            collector.line(line, at_line, empty && line.starts_with(event_tag));
                            empty = line == "\n" || line == "\r\n";
                            at_line = end;
                        }
                        rescan = rescan || part.games.size() != 1 || part.games.front().begin != 0 || !collector.clean() || !LineScanner::starts_tag(text);
                        assembled += text;
                    }
                    assembled += original.substr(body.size());
                }
                write(assembled);
                written += assembled.size();
            }
            if (observer) observer(run.end, file->size());
        }
        output_owner.reset();
        flush_to_disk(staging);
        if (stop.stop_requested()) throw std::runtime_error("cancelled");

        const std::unique_lock lock(data_->mutex);
        // Windows does not replace an open file. If that fails, the original opens again as it was.
        const auto original = data_->path;
        const bool replaces = fs::exists(destination) && fs::equivalent(destination, original);
        if (replaces) {
            file.reset();
            data_->file = std::make_shared<const File>();
        }
        std::error_code publish_error;
        for (int retry = 0; retry < 50; ++retry) {
            // A scanner or a reader that is about to finish can hold the file for a moment.
            fs::rename(staging, destination, publish_error);
            if (!publish_error) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        const auto reopen = [this](const fs::path& path) {
            for (int retry = 0;; ++retry) {
                try {
                    data_->file = std::make_shared<const File>(path);
                    return;
                } catch (const std::exception&) {
                    if (retry == 50) {
                        data_->games.clear();
                        throw std::runtime_error("the file is intact but cannot be opened again; close it and open it once more");
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
            }
        };
        if (publish_error) {
            if (replaces) reopen(original);
            throw std::system_error(publish_error, "cannot replace the file");
        }
        staging.clear();
        data_->path = destination;
        reopen(destination);
        data_->edits.clear();
        data_->changes.clear();
        for (std::uint32_t i = 0; i < total; ++i) {
            data_->games[i].begin = begins[i];
            data_->games[i].tags_changed = 0;
        }
        data_->tags_changed = 0;
        data_->scanned = data_->file->size();
        return rescan;
    } catch (const std::exception& error) {
        remove_staging();
        return std::unexpected(error.what());
    }
}

}
