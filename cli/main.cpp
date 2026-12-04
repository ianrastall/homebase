#include <chesscore/version.hpp>

#include <iostream>
#include <string_view>

int main(int argc, char* argv[])
{
    const std::string_view command = argc > 1 ? argv[1] : "--help";
    if (argc <= 2 && command == "--help") {
        std::cout << "Open Chess Database command line\n\nUsage: ocdb-cli [--help | --version]\n";
        return 0;
    }
    if (argc == 2 && command == "--version") {
        std::cout << "ocdb-cli " << chesscore::version() << '\n';
        return 0;
    }

    std::cerr << "Invalid arguments. Run ocdb-cli --help.\n";
    return 2;
}
