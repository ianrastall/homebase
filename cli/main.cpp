#include <chesscore/database.hpp>
#include <chesscore/version.hpp>

#include <cstdio>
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
    std::ofstream file(destination, std::ios::binary | std::ios::noreplace);
    if (!file) {
        throw std::runtime_error("cannot create output PGN; check whether it already exists");
    }
    auto result = chesscore::export_pgn(database, file);
    file.close();
    if (!result || !file) {
        std::error_code cleanup_error;
        std::filesystem::remove(destination, cleanup_error);
        if (result) {
            throw std::runtime_error("cannot finish writing output PGN");
        }
    }
    return report(result, "Exported");
}

int run(std::span<const path> args)
{
    if (args.empty() || (args.size() == 1 && args[0] == "--help")) {
        std::cout << "Open Chess Database command line\n\n"
                  << "Usage:\n"
                  << "  ocdb-cli import <input.pgn|-> <database.ocdb> [--latin1|--mixed-encoding]\n"
                  << "  ocdb-cli export <database.ocdb> [output.pgn|-]\n"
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
