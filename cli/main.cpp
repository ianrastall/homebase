#include <chesscore/database.hpp>
#include <chesscore/maintenance.hpp>
#include <chesscore/player_names.hpp>
#include <chesscore/version.hpp>
#include <chesscore/opening_tree.hpp>
#include <chesscore/pgn_source.hpp>

#include <chrono>
#include <cstdio>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

using std::filesystem::path;

void binary_mode(std::FILE* file)
{
#ifdef _WIN32
    if (_setmode(_fileno(file), _O_BINARY) < 0) {
        throw std::runtime_error("cannot set binary I/O mode");
    }
#else
    (void)file;
#endif
}

int report(const std::expected<std::uint64_t, std::string>& result, const char* operation)
{
    if (!result) {
        std::cerr << result.error() << '\n';
        return 1;
    }
    std::cerr << operation << ' ' << *result << " games.\n";
    return 0;
}

int import_games(const path& input, const path& destination, chesscore::PgnEncoding encoding)
{
    if (input == "-") {
        binary_mode(stdin);
        return report(chesscore::import_pgn(std::cin, destination, encoding), "Imported");
    }
    std::ifstream file(input, std::ios::binary);
    if (!file) {
        throw std::runtime_error("cannot open input PGN");
    }
    return report(chesscore::import_pgn(file, destination, encoding), "Imported");
}

int export_games(const path& database, const path& destination)
{
    if (destination == "-") {
        binary_mode(stdout);
        auto result = chesscore::export_pgn(database, std::cout);
        std::cout.flush();
        if (!std::cout && result) {
            throw std::runtime_error("cannot finish writing PGN to stdout");
        }
        return report(result, "Exported");
    }
    return report(chesscore::export_databases(std::span(&database, 1), destination), "Exported");
}

class Stopwatch {
public:
    // Milliseconds since the last call.
    long long lap()
    {
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_).count();
        start_ = now;
        return elapsed;
    }

private:
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

std::shared_ptr<chesscore::PgnSource> index_pgn(const path& file, Stopwatch& watch)
{
    auto source = chesscore::PgnSource::open(file);
    if (!source) throw std::runtime_error(source.error());
    if (const auto scanned = (*source)->scan(); !scanned) throw std::runtime_error(scanned.error());
    std::cerr << "Indexed " << (*source)->status().games << " games in " << watch.lap() << " ms.\n";
    return std::move(*source);
}

int check_pgn(const path& file)
{
    using chesscore::PgnColumn;
    Stopwatch watch;
    const auto source = index_pgn(file, watch);
    const auto problems = source->check();
    if (!problems) throw std::runtime_error(problems.error());
    for (const auto& problem : *problems)
        std::cout << problem.game + 1 << '\t' << source->value(problem.game, PgnColumn::white) << '\t'
                  << source->value(problem.game, PgnColumn::black) << '\t' << problem.message << '\n';
    std::cerr << problems->size() << " games have problems. Checked in " << watch.lap() << " ms.\n";
    return problems->empty() ? 0 : 1;
}

int change_pgn_tag(std::span<const path> args)
{
    using chesscore::PgnColumn;
    const auto utf8 = [](const path& text) {
        const auto bytes = text.u8string();
        return std::string(bytes.begin(), bytes.end());
    };
    const std::pair<const char*, std::vector<PgnColumn>> names[]{{"player", {PgnColumn::white, PgnColumn::black}}, {"event", {PgnColumn::event}},
        {"site", {PgnColumn::site}}, {"date", {PgnColumn::date}}, {"round", {PgnColumn::round}}, {"eco", {PgnColumn::eco}}};
    const auto* const tag = std::ranges::find_if(names, [&](const auto& name) { return args[2] == name.first; });
    if (tag == std::end(names)) throw std::runtime_error("unknown tag; use player, event, site, date, round or eco");
    Stopwatch watch;
    const auto source = index_pgn(args[0], watch);
    const auto changed = source->change_value(tag->second, utf8(args[3]), utf8(args[4]));
    if (!changed) throw std::runtime_error(changed.error());
    std::cerr << "Changed " << *changed << " games in " << watch.lap() << " ms.\n";
    if (exists(args[1])) throw std::runtime_error("the output file already exists");
    if (const auto saved = source->save(args[1]); !saved) throw std::runtime_error(saved.error());
    std::cerr << "Saved in " << watch.lap() << " ms.\n";
    return 0;
}

void print_problems(const std::vector<chesscore::DatabaseProblem>& problems)
{
    for (const auto& problem : problems) {
        if (problem.game) std::cout << *problem.game + 1;
        std::cout << '\t' << problem.message << '\n';
    }
}

int check_database(const path& database)
{
    Stopwatch watch;
    const auto check = chesscore::check_database(database);
    if (!check) throw std::runtime_error(check.error());
    print_problems(check->problems);
    std::cerr << "Checked " << check->games << " games, " << check->edited << " of them edited, in " << watch.lap() << " ms. "
              << check->problem_count << " problems. "
              << (check->compared ? "The checksums were compared.\n" : check->recorded ? "Checksums were added.\n" : "There are no checksums.\n");
    if (check->index_removed) std::cerr << "The position index was wrong and has been removed.\n";
    return check->problem_count == 0 ? 0 : 1;
}

int compact_database(const path& database)
{
    Stopwatch watch;
    const auto result = chesscore::compact_database(database);
    if (!result) throw std::runtime_error(result.error());
    std::cerr << "Merged " << result->merged << " edited games in " << watch.lap() << " ms. " << result->bytes_before << " bytes before, "
              << result->bytes_after << " after.\n";
    return 0;
}

int salvage_database(const path& database, const path& destination)
{
    const auto result = chesscore::salvage_database(database, destination);
    if (!result) throw std::runtime_error(result.error());
    print_problems(result->problems);
    std::cerr << "Copied " << result->games << " games. Skipped " << result->skipped << ".\n";
    return result->skipped == 0 ? 0 : 1;
}

int run(std::span<const path> args)
{
    if (args.empty() || (args.size() == 1 && args[0] == "--help")) {
        std::cout << "Open Chess Database command line\n\n"
                  << "Usage:\n"
                  << "  ocdb-cli import <input.pgn|-> <database.ocdb> [--latin1|--mixed-encoding]\n"
                  << "  ocdb-cli export <database.ocdb> [output.pgn|-]\n"
                  << "  ocdb-cli position <database.ocdb> \"<FEN>\" [--chess960]\n"
                  << "  ocdb-cli index-positions <database.ocdb>\n"
                  << "  ocdb-cli export-player-names <database.ocdb> <names.tsv>\n"
                  << "  ocdb-cli pack-player-names <names.tsv> <names.bin>\n"
                  << "  ocdb-cli normalize-player-names <database.ocdb> <names.tsv|names.bin> <output.ocdb>\n"
                  << "  ocdb-cli check <database.ocdb>\n"
                  << "  ocdb-cli compact <database.ocdb>\n"
                  << "  ocdb-cli copy-readable <database.ocdb> <output.ocdb>\n"
                  << "  ocdb-cli check-pgn <file.pgn>\n"
                  << "  ocdb-cli change-pgn-tag <input.pgn> <output.pgn> <player|event|site|date|round|eco> \"<old value>\" \"<new value>\"\n"
                  << "  ocdb-cli --version\n";
        return 0;
    }
    if (args.size() == 1 && args[0] == "--version") {
        std::cout << "ocdb-cli " << chesscore::version() << '\n';
        return 0;
    }
    if (args[0] == "import" && (args.size() == 3 || args.size() == 4)) {
        if (args.size() == 3) {
            return import_games(args[1], args[2], chesscore::PgnEncoding::utf8);
        }
        if (args[3] == "--latin1") {
            return import_games(args[1], args[2], chesscore::PgnEncoding::latin1);
        }
        if (args[3] == "--mixed-encoding") {
            return import_games(args[1], args[2], chesscore::PgnEncoding::mixed_utf8_windows1252);
        }
    }
    if (args[0] == "export" && (args.size() == 2 || args.size() == 3)) {
        return export_games(args[1], args.size() == 3 ? args[2] : path("-"));
    }
    if (args[0] == "position" && (args.size() == 3 || (args.size() == 4 && args[3] == "--chess960"))) {
        const auto source = chesscore::open_game_source(args[1]);
        if (!source) throw std::runtime_error(source.error());
        const auto sources = std::span(&*source, 1);
        const auto tree = chesscore::search_position(sources, {args[2].string(), args.size() == 4},
            chesscore::PositionIndex::open(sources).get());
        if (!tree) throw std::runtime_error(tree.error());
        std::cout << "SAN\tUCI\tGames\tWhite\tDraws\tBlack\tUnfinished\n";
        for (const auto& move : tree->moves) {
            std::cout << move.san << '\t' << move.uci << '\t' << move.games() << '\t' << move.white << '\t'
                      << move.draws << '\t' << move.black << '\t' << move.unfinished << '\n';
        }
        std::cerr << tree->matches.size() << " games matched. " << tree->ended << " ended here.\n";
        return 0;
    }
    if (args[0] == "index-positions" && args.size() == 2) {
        const auto source = chesscore::open_game_source(args[1]);
        if (!source) throw std::runtime_error(source.error());
        const auto index = chesscore::PositionIndex::build(std::span(&*source, 1), {}, {}, 1);
        if (!index) throw std::runtime_error(index.error());
        if (source->games != 0 && !(*index)->saved()) throw std::runtime_error("cannot save the position index in the database folder");
        std::cerr << "Indexed the positions of " << source->games << " games.\n";
        return 0;
    }
    if (args[0] == "pack-player-names" && args.size() == 3) {
        const auto packed = chesscore::pack_player_names(args[1], args[2]);
        if (!packed) throw std::runtime_error(packed.error());
        std::cerr << "Packed " << *packed << " aliases.\n";
        return 0;
    }
    if (args[0] == "export-player-names" && args.size() == 3) {
        const auto source = chesscore::open_game_source(args[1]);
        if (!source) throw std::runtime_error(source.error());
        const auto exported = chesscore::export_player_names(std::span(&*source, 1), args[2]);
        if (!exported) throw std::runtime_error(exported.error());
        std::cerr << "Exported " << *exported << " names.\n";
        return 0;
    }
    if (args[0] == "normalize-player-names" && args.size() == 4) {
        const auto source = chesscore::open_game_source(args[1]);
        if (!source) throw std::runtime_error(source.error());
        const auto normalized = chesscore::normalize_player_names(std::span(&*source, 1), args[2], args[3]);
        if (!normalized) throw std::runtime_error(normalized.error());
        std::cerr << "Replaced " << normalized->replacements << " player-name tags in " << normalized->games << " games.\n";
        return 0;
    }
    if (args[0] == "check" && args.size() == 2) return check_database(args[1]);
    if (args[0] == "compact" && args.size() == 2) return compact_database(args[1]);
    if (args[0] == "copy-readable" && args.size() == 3) return salvage_database(args[1], args[2]);
    if (args[0] == "check-pgn" && args.size() == 2) return check_pgn(args[1]);
    if (args[0] == "change-pgn-tag" && args.size() == 6) return change_pgn_tag(args.subspan(1));

    std::cerr << "Invalid arguments. Run ocdb-cli --help.\n";
    return 2;
}

}

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[])
#else
int main(int argc, char* argv[])
#endif
{
    try {
        const std::vector<path> args(argv + 1, argv + argc);
        return run(args);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
