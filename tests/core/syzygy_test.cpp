#include <chesscore/syzygy.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <memory>

using chesscore::TablebasePosition;
using chesscore::TablebaseProbe;
using chesscore::TablebaseResult;
using chesscore::probe_syzygy;

namespace {

TablebaseResult findMove(const TablebaseProbe& probe, std::string_view san)
{
    const auto found = std::ranges::find(probe.moves, san, &chesscore::TablebaseMove::san);
    REQUIRE(found != probe.moves.end());
    return found->result;
}

}

TEST_CASE("Syzygy lists legal moves with explicit gaps and handles terminal positions", "[syzygy]")
{
    CHECK(probe_syzygy("4k3/8/8/8/8/8/8/4K2R w K - 0 1", false, {}).position == TablebasePosition::unsupported);
    CHECK(probe_syzygy("7k/6Q1/5K2/8/8/8/8/8 b - - 0 1", false, {}).position == TablebasePosition::checkmate);
    CHECK(probe_syzygy("7k/5Q2/5K2/8/8/8/8/8 b - - 0 1", false, {}).position == TablebasePosition::stalemate);
    const auto probe = probe_syzygy("7k/8/5KQ1/8/8/8/8/8 w - - 0 1", false, {});
    REQUIRE(probe.position == TablebasePosition::moves);
    CHECK(findMove(probe, "Qg7#") == TablebaseResult::win);
    CHECK(findMove(probe, "Qf7") == TablebaseResult::draw);
    CHECK(findMove(probe, "Qg5") == TablebaseResult::unavailable);
}

TEST_CASE("Syzygy decodes local wins, losses, draws, promotions, and the fifty-move clock", "[syzygy]")
{
    std::filesystem::path directory;
#ifdef _MSC_VER
    wchar_t* folder = nullptr;
    std::size_t size = 0;
    REQUIRE(_wdupenv_s(&folder, &size, L"OCDB_TEST_SYZYGY") == 0);
    const std::unique_ptr<wchar_t, decltype(&std::free)> value(folder, std::free);
    if (value) directory = value.get();
#else
    if (const auto* folder = std::getenv("OCDB_TEST_SYZYGY")) directory = folder;
#endif
    if (directory.empty()) SKIP("Set OCDB_TEST_SYZYGY to the folder containing the local three-piece tablebases.");
    const auto quiet = probe_syzygy("7k/8/5KQ1/8/8/8/8/8 w - - 0 1", false, directory);
    CHECK(findMove(quiet, "Qg5") == TablebaseResult::win);
    CHECK(findMove(quiet, "Qf7") == TablebaseResult::draw);
    const auto nearDraw = probe_syzygy("7k/8/5KQ1/8/8/8/8/8 w - - 99 1", false, directory);
    CHECK(findMove(nearDraw, "Qg7#") == TablebaseResult::win);
    CHECK(findMove(nearDraw, "Qg5") == TablebaseResult::draw);
    const auto black = probe_syzygy("7k/8/5K2/6Q1/8/8/8/8 b - - 0 1", false, directory);
    REQUIRE(black.moves.size() == 1);
    CHECK(findMove(black, "Kh7") == TablebaseResult::loss);
    const auto promotion = probe_syzygy("8/P7/3k4/8/8/8/8/K7 w - - 0 1", false, directory);
    CHECK(findMove(promotion, "a8=Q") == TablebaseResult::win);
    CHECK(findMove(promotion, "a8=N") == TablebaseResult::draw);
    chesscore::reload_syzygy();
}
