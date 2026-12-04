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

## Clipbase and Opening Books in 0.3.0

The desktop importer appends to a disk-backed, session-only Clipbase. The Jobs panels show file progress, completed games, and throughput, with cancellation. Clipbase can page through game headers, combine its batches into a new `.ocdb` without parsing their PGNs again, and export all of its games as PGN. The named CLI import still writes to the requested destination.

Opening Books reads standard-chess Polyglot records, browses a position by FEN, and follows book moves. PGN surveys start at the displayed position and preserve alternative moves and weights. The exporter limits depth and detects repetitions to bound traversal. In the same window, a configured Windows Polyglot executable can build a `.bin` from PGN. The workspace has a known working executable at `D:/Software/polyglot-win.exe`.

Both Windows presets passed the full suite, including the Clipbase import, page, and save sequence and a book built by the actual Polyglot executable from a Unicode-named PGN. The book was opened and exported as a PGN survey. The full local Super Cuba archive imported all 228,707 games. Older builds stopped at game 129,559 on its `chess 960` spelling.

On the same 130,311,930-byte prefix of that archive, two Release runs per version averaged 10.001 seconds with 0.2.0 and 5.006 seconds with 0.3.0. The 129,558 games produced matching hashes for all three native database files. These are local elapsed times for the mixed-encoding import path.

The 0.3.0 setup is `build/installer/HomebaseSetup.exe`. The native five-window smoke test passed on Windows with the Qt SDK removed from `PATH`. The existing installed 0.2.0 was preserved while verifying the new build. The installer retains the application ID and the previous install-directory behavior.
