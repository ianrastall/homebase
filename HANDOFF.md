# Handoff

## Phase 1

The Windows scaffold provides a shared dark Qt Widgets workspace, four independently dockable top-level shells, and navigation from each window. The `Databases` window opens first. The CLI and C ABI expose the same release version as the app. The C ABI also exposes its independent ABI version.

The Phase 1 test suite exercises the Qt-free core and CLI, the ABI from an actual C caller, view-model navigation under `QCoreApplication`, and the desktop navigation and window lifecycle with the Qt offscreen platform.

## Verification on December 4, 2026

- The Debug and Release presets configured and built with Kitware CMake 4.4.3, MSVC 19.52.37029 in `/std:c++23` mode, and Qt 6.12.1. Each passed all five CTest entries, including closing and reopening dock panels from the desktop menus.
- The separate headless Release build passed its three tests with the desktop targets disabled. On this workstation vcpkg built Catch2 with the installed MSVC 14.44 toolset. The project and test executables were built with MSVC 14.52.
- The local Release application was deployed with `windeployqt` and passed its native Windows smoke test with the Qt kit removed from `PATH`.
- `D:\titania\toolchain\Enter-Toolchain.ps1` activates the isolated toolchain used for these checks on this workstation. It lived in `build/` until the move to Titania. The standard setup is documented in `README.md`.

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

## Throughput pass on December 4, 2026

Profiling showed that a single thread tokenizing PGN limited import. Export spent most of its time in per-token `std::ostream` locking and locale work. Column sorts scanned the database on one thread.

- Import cuts the input into batches of whole games on the reading thread. `GameStarts` follows comments, tag values, escape lines, variation depth, and result tokens to find each game's first byte without tokenizing it. Workers then tokenize, replay, and encode the batches. The next 1 MiB block is read in the background, and batch buffers are reused.
- The tokenizer classifies bytes with a lookup table, scans whitespace and symbols directly in memory, skips UTF-8 conversion for ASCII text, and no longer calls vectorized searches on short tokens.
- Export formats batches into memory on worker threads and writes them in order. Each move is checked for legality once. Import and export share `OrderedJobs` and use up to 16 workers.
- Sorts of at least 131,072 games scan contiguous slices in parallel and merge their dictionaries.

These are Release timings on this 16-thread workstation, with warm file caches.

| Workload | Before | After |
| --- | --- | --- |
| Import, 130 MB Cuba prefix, 129,558 games | 2.11 s | 0.55 s |
| Import, full Cuba archive, 228,707 games | 3.83 s | 0.95 s |
| Export, 129,558 games | 10.64 s | 0.50 s |
| Sort, 12.9 million-game fixture, White | 3.82 s | 0.76 s |

The previous sequential build and this one produced byte-identical databases and identical messages for the Cuba prefix, the full archive, `greatest-tournaments.pgn`, and the twelve PGNs in `D:/tournaments`, in both UTF-8 and mixed-encoding modes, and for an import from standard input. The same held for a generated corpus of boundary edge cases, which the core tests also import. Exports were byte-identical. All 50 columns of the full archive sorted identically to an independent stable `CompareStringEx` sort. Both Windows presets passed all five tests.

The reading thread now spends most of its time in `GameStarts` and in `ReadFile`, at roughly 0.3 s and 0.1 s for the prefix.

## Move to Titania on December 4, 2026

The repository moved from `D:\homebase` to `D:\titania\homebase` with its history and uncommitted work. The pinned MSVC 14.52, Qt 6.12.1 and vcpkg toolchain moved from `build/deps` to `D:\titania\toolchain`, shared by all Titania apps. The Release preset was configured fresh, built, and passed all five tests from the new location. Homebase is the first Titania app. Adopting `titania-ui` (theme, settings, About, docking, CMake helpers, installer tooling and style check) is the next structural step; the app keeps the `Homebase.OpenChessDb` AppUserModelID and its installer `AppId`.

## titania-ui adoption on December 4, 2026

Homebase builds on `titania-ui` v0.2.0, fetched by tag from https://github.com/ianrastall/titania-ui, so a clone of Homebase builds on its own. Set `TITANIA_UI_REPOSITORY` to fetch from another copy, or `FETCHCONTENT_SOURCE_DIR_TITANIA_UI` to build against a working copy.

- The build uses `titania_configure_project`, `titania_set_warnings` and `titania_add_app`. Executables, DLLs and tests now land in `build/<preset>/bin`. `TITANIA_BUILD_GUI` and `TITANIA_REQUIRE_MSVC_1452` replace the `OCDB_` options. The ADS fetch and its patch moved into `titania::ui_docking`. The executable gains a version resource; its icon is the default window icon.
- `app/theme.*` is gone. The theme now follows the Windows accent by default instead of the fixed teal, with **File > Settings** (Ctrl+,) in every window to choose a custom accent. **File > Exit** closes the workspace. **Help > About Homebase** is the shared Titania dialog.
- Settings moved from `HKCU\Software\Homebase\Homebase` to `HKCU\Software\Titania\Homebase`. The first start copies the old values (column choices, the Polyglot path) once and leaves the old key in place.
- `installer/build.ps1` uses `Build-TitaniaInstaller.ps1` with the same AppId, AppUserModelID, setup name and payload. Setup prefers `D:\Homebase` when drive D exists, otherwise `%LOCALAPPDATA%\Programs\Homebase`; an upgrade keeps the existing folder. `installer/test.ps1` replaces `build/Verify-HomebaseSetup.ps1`.
- A `style.check` test now covers `app` and `viewmodels`. Both presets passed all six tests, and `HomebaseSetup.exe` 0.4.0 built.

## 0.5.0 stabilization and database filters on December 6, 2026

- File exports from Clipbase and the CLI stage PGN in the destination folder and publish only after the file closes successfully. A failed or cancelled export leaves the destination unpublished. Concurrent exports to the same destination preserve the first complete output. Force-terminating an active export left the destination unpublished, and retrying it produced the expected PGN. Streaming to stdout still writes games incrementally.
- The Games pane filters saved databases and Clipbase by either player, event, and PGN date year. Filtering, sorting, and paging share the same source order, and the view model reuses the selection when paging or reversing a sort. Cancelling preserves the last successful page. An import into Clipbase leaves a saved database open.
- Both Windows presets passed all six checks. The headless Release build passed all three checks. The 0.5.0 installer upgraded `D:\Homebase`. The Start shortcut targets that folder, carries `Homebase.OpenChessDb`, and the installed app and CLI run with the Qt SDK off `PATH`.

Release measurements on the same 16-thread Windows workstation, using warm file caches and the median of three timed runs per build:

| Workload | 0.4.0 | 0.5.0 |
| --- | ---: | ---: |
| Import, 130 MB Cuba prefix, 129,558 games | 0.58 s | 0.57 s |
| Export, 129,558 games | 0.60 s | 0.62 s |
| Sort, 12.9 million-game synthetic fixture, White Elo | 0.88 s | 0.86 s |
| Filter the same fixture by player, event, and year | | 0.78 s |
| Sort the resulting 258,000 games by White Elo | | 0.41 s |

The Cuba imports produced identical hashes for all three database files across runs. Exported PGNs were also byte-identical. The full-table sort produced the same order and tie groups, and all 258,000 selected ordinals and their sorted order matched independently derived results. A cold baseline sort took 82 seconds on the same fixture, so the warm timings do not describe first access from storage.

The multi-million-game check used `D:\pgn\twic\twic_collection.pgn`. The original stopped at a forfeit recorded as `(+)-(-)`. For the benchmark, pgn-extract 22-07 normalized a copy in ten game-aligned slices. The benchmark selected standard starting positions and main lines with consistent result tags and terminators. This produced 3,609,027 games from 3,289,851,253 input bytes. Release imported them in 32.709 s, reopened and exported them in 36.929 s, and reimported the export in 40.875 s. The original and reimported databases had identical SHA-256 hashes for `header.bin`, `games.idx`, and `moves.dat`. The raw archive still requires normalization and result cleanup for a full import.

Phase 3 continues with the Players and Tournaments tabs and a game preview. Keep the storage format provisional until the header layout and move codec comparison are complete.
