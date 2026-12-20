#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chesscore {

// The tags that the file index keeps for every game.
enum class PgnColumn : std::uint8_t { white, white_elo, black, black_elo, result, date, round, event, site, eco };
inline constexpr std::size_t pgn_columns = 10;
[[nodiscard]] std::string_view pgn_column_tag(PgnColumn column);

enum class PgnTextKind : std::uint8_t { ascii, utf8, windows1252 };

struct PgnSourceStatus {
    std::uint64_t size = 0;
    std::uint64_t scanned = 0;
    std::uint32_t games = 0;
    std::uint32_t modified = 0;
    bool complete = false;
    bool utf8 = false;        // Some text is UTF-8 beyond ASCII.
    bool windows1252 = false; // Some text is not valid UTF-8.
};

// One game as it was opened. The bytes keep the file's encoding and line breaks.
struct PgnSourceGame {
    std::string file;  // As saved in the file, without the blank lines after the game.
    std::string bytes; // With the edits so far.
    std::string text;  // The same as UTF-8 with single line feeds.
    PgnTextKind kind = PgnTextKind::ascii;
};

// File bytes as the editor shows them: UTF-8 with single line feeds.
[[nodiscard]] std::string pgn_display_text(std::string_view bytes);

struct PgnListRequest {
    std::string text;               // Every word must occur in one of the tags.
    std::vector<PgnColumn> columns; // With a value: only games with that exact value in one of these.
    std::optional<std::string> value;
    std::optional<std::vector<std::uint32_t>> games; // Only these games, in file order.
    std::optional<PgnColumn> sort;
    bool descending = false;
};

struct PgnValue {
    std::string text;
    std::uint32_t games;
};

struct PgnGameProblem {
    std::uint32_t game;
    std::string message;
};

// A PGN file that is edited in place. The file is indexed once and read as needed, so memory follows the number
// of games. Edits stay in memory until the file is saved. Other programs can read the file while it is open, but
// not change it.
//
// Calls are safe from several threads, except that scan, change_value, undo_change and save must not overlap each
// other, and the last three must not overlap an edit. Games can be edited while the scan is still running.
class PgnSource {
public:
    using Observer = std::function<void(std::uint64_t done, std::uint64_t total)>;

    [[nodiscard]] static std::expected<std::shared_ptr<PgnSource>, std::string> open(const std::filesystem::path& path);
    ~PgnSource();

    // Indexes the file. Games become available in file order while it runs.
    [[nodiscard]] std::expected<void, std::string> scan(std::stop_token stop = {}, const Observer& observer = {});
    [[nodiscard]] PgnSourceStatus status() const;
    [[nodiscard]] std::filesystem::path path() const;

    [[nodiscard]] std::string value(std::uint32_t game, PgnColumn column) const;
    [[nodiscard]] bool modified(std::uint32_t game) const;

    [[nodiscard]] std::expected<PgnSourceGame, std::string> read(std::uint32_t game) const;
    // Keeps new text for a game. Bytes outside the changed part stay as they are. Spaces and empty lines at the end
    // are not kept, because the file has its own there. Empty text deletes the game.
    void edit(std::uint32_t game, PgnSourceGame& opened, std::string_view text);

    // Changes a tag value in every game that has it in one of the columns. An empty optional means no such tag.
    [[nodiscard]] std::expected<std::uint32_t, std::string> change_value(std::span<const PgnColumn> columns,
        const std::optional<std::string>& from, const std::string& to, std::stop_token stop = {});
    // Undoes the last change of values, except in games whose tag was edited since.
    std::uint32_t undo_change();
    [[nodiscard]] bool can_undo_change() const;

    // The distinct values in these columns, in natural order.
    [[nodiscard]] std::expected<std::vector<PgnValue>, std::string> values(std::span<const PgnColumn> columns, std::stop_token stop = {}) const;
    [[nodiscard]] std::expected<std::vector<std::uint32_t>, std::string> list(const PgnListRequest& request, std::stop_token stop = {}) const;
    // Reads every game with the importer's rules and returns those that fail.
    [[nodiscard]] std::expected<std::vector<PgnGameProblem>, std::string> check(std::stop_token stop = {}, const Observer& observer = {}) const;

    // Writes a new file beside the destination and then replaces it. Until then the original is untouched.
    // Returns whether the file must be scanned again, because an edit changed how it divides into games.
    [[nodiscard]] std::expected<bool, std::string> save(const std::filesystem::path& destination, std::stop_token stop = {}, const Observer& observer = {});

private:
    struct Data;
    explicit PgnSource(std::unique_ptr<Data> data);
    std::unique_ptr<Data> data_;
};

}
