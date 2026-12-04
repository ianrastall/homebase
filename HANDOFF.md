# Handoff

## Phase 1

The Windows scaffold provides a shared dark Qt Widgets workspace, four independently dockable top-level shells, and navigation from each window. The `Databases` window opens first. The CLI and C ABI expose the same release version as the app. The C ABI also exposes its independent ABI version.

The Phase 1 test suite exercises the Qt-free core and CLI, the ABI from an actual C caller, view-model navigation under `QCoreApplication`, and the desktop navigation and window lifecycle with the Qt offscreen platform.

## Verification on December 4, 2026

- The Debug and Release presets configured and built with Kitware CMake 4.4.3, MSVC 19.52.37029 in `/std:c++23` mode, and Qt 6.12.1. Each passed all five CTest entries, including closing and reopening dock panels from the desktop menus.
- The separate headless Release build passed its three tests with the desktop targets disabled. On this workstation vcpkg built Catch2 with the installed MSVC 14.44 toolset. The project and test executables were built with MSVC 14.52.
- The local Release application was deployed with `windeployqt` and passed its native Windows smoke test with the Qt kit removed from `PATH`.
- `build/Enter-Phase1Build.ps1` activates the isolated toolchain used for these checks on this workstation. The standard setup is documented in `README.md`.

## Phase 2

The first Phase 2 slice creates a new `.ocdb` directory from PGN in the Databases window or the CLI. The core can reopen and export its binary files. It saves two-byte moves, starting positions, Chess960, nested variations, comments, NAGs, additional tags, and ChessBase-style analysis null moves. PGN export normalizes formatting. The format is provisional.

- On Windows 11 Pro x64, with MSVC 14.52 and Qt 6.12.1, all five tests passed in both Debug and Release and all three tests passed in the separate headless Release build.
- The installed `ocdb-cli` imported and exported 223 U.S. Masters games. The external Zstandard-to-stdin test also imported all 223 games.
- `greatest-tournaments.pgn` (8,400,526 bytes) imported directly in mixed-encoding mode. The 6,791 games occupied 5,826,484 bytes across the three native files. The import took 0.591 seconds in this run. Exporting and reimporting produced matching SHA-256 hashes for all three files.
- `build/installer/HomebaseSetup.exe` was verified by a temporary per-user install on Windows 11. The Start shortcut pointed to the installed executable and declared `Homebase.OpenChessDb`. The installed app and CLI passed with the Qt SDK off `PATH`. The unsigned setup file remains available in `build/installer/`.

The remaining data work includes memory mapping, header fields for efficient filtering, deduplicated names, a corpus of several million games, and comparison of move codecs before freezing the format. The Database window will browse saved games as its data workflow comes online.
