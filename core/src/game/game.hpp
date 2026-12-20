#pragma once

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4702) // The library's quiet-only move generator returns before its en passant branch.
#endif
#include <chess.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chesscore::detail {

using Tags = std::vector<std::pair<std::string, std::string>>;

enum class Result : std::uint8_t { unfinished, white_win, black_win, draw };

// Event bytes are odd. A move's first byte is even, so it takes exactly two bytes.
enum class EventKind : std::uint8_t { move = 0, comment = 1, line_comment = 3, nag = 5, branch = 7, end_branch = 9 };

struct Event {
    EventKind kind;
    std::uint16_t value = 0;
    std::uint32_t end = 0; // Where the token ends in the text that PgnReader reads. It fills padding.
    std::string text;
};

struct Game {
    Tags tags;
    std::vector<Event> events;
    Result result = Result::unfinished;
    std::uint32_t result_index = 0;
    std::uint32_t result_end = 0;
};

inline constexpr std::uint32_t max_game_bytes = 64 * 1024 * 1024;
inline constexpr std::uint32_t max_game_events = 250'000;
inline constexpr std::size_t max_variation_depth = 256;

[[nodiscard]] std::string_view tag(const Tags& tags, std::string_view name);
[[nodiscard]] std::string normalized_variant(std::string_view name);
[[nodiscard]] bool is_chess960(std::string_view normalized);
[[nodiscard]] std::string_view result_text(Result result);
[[nodiscard]] std::uint16_t encode_move(chess::Move move);

class Replay {
public:
    explicit Replay(const Tags& tags);

    [[nodiscard]] const chess::Board& board() const noexcept { return board_; }
    [[nodiscard]] bool inside_variation() const noexcept { return !continuations_.empty(); }
    [[nodiscard]] chess::Move decode_move(std::uint16_t code) const;
    [[nodiscard]] chess::Move play_san(std::string_view san);
    // legal() accepts analysis null moves outside check. apply() plays a move that legal() accepted.
    [[nodiscard]] bool legal(chess::Move move) const;
    void apply(chess::Move move);
    void play(chess::Move move);
    void branch();
    void end_branch();

private:
    struct Continuation {
        chess::Board board;
        chess::Move preceding;
    };

    chess::Board board_;
    chess::Move preceding_{chess::Move::NO_MOVE};
    std::vector<Continuation> continuations_;
};

}
