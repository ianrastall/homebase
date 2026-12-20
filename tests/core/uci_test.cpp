#include <chesscore/uci.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("Stockfish scores and principal variations are parsed and oriented from White")
{
    const auto info = chesscore::parse_uci_info("info depth 18 seldepth 22 multipv 3 score cp -76 nodes 123 nps 4294967299 pv e7e5 g1f3");
    REQUIRE(info);
    CHECK(info->multipv == 3);
    CHECK(info->depth == 18);
    CHECK(info->nodes_per_second == 4294967299ull);
    CHECK(info->pv == "e7e5 g1f3");
    const auto score = chesscore::white_score(info->score, false);
    CHECK(chesscore::evaluation_text(score) == "+0.76");
    CHECK(chesscore::white_evaluation_share(score) > 50);
    CHECK(chesscore::white_evaluation_share(info->score) < 50);
    const auto bound = chesscore::parse_uci_info("info depth 19 score cp 97 lowerbound pv e2e4");
    REQUIRE(bound);
    CHECK(bound->bounded);
    CHECK_FALSE(chesscore::parse_uci_info("info string depth 19 score mate 6"));
    CHECK_FALSE(chesscore::parse_uci_info("info depth 19 score cp no-value"));

    const auto mate = chesscore::parse_uci_info("info depth 0 score mate 0");
    REQUIRE(mate);
    const auto whiteWins = chesscore::white_score(mate->score, false);
    CHECK(chesscore::evaluation_text(whiteWins) == "#0");
    CHECK(chesscore::evaluation_text(mate->score) == "#-0");
    CHECK(chesscore::white_evaluation_share(whiteWins) == 100);
    const auto stored = chesscore::read_evaluation("A note [%eval #-0,0] after mate");
    REQUIRE(stored);
    CHECK(chesscore::white_evaluation_share(*stored) == 0);
    CHECK_FALSE(chesscore::read_evaluation("[%eval nan]"));

    CHECK(chesscore::format_uci_pv("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", false,
        "d2d4 g8f6 c2c4 g8g5") == "1. d4 Nf6 2. c4");
    CHECK(chesscore::format_uci_pv("r3k2r/8/8/8/8/8/8/R3K2R b HAha - 0 7", true, "e8h8") == "7... O-O");
}

TEST_CASE("Move quality compares the best and played scores from the same side")
{
    CHECK(chesscore::move_quality_nag({35}, {10}) == 0);
    CHECK(chesscore::move_quality_nag({35}, {-25}) == 6);
    CHECK(chesscore::move_quality_nag({35}, {-85}) == 2);
    CHECK(chesscore::move_quality_nag({35}, {-215}) == 4);
    CHECK(chesscore::move_quality_nag({35}, {-2, true}) == 4);
    CHECK(chesscore::move_quality_nag({-10, true}, {-2, true}) == 0);
}
