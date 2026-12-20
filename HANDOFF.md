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

## 0.6.0 Database window and Board handoff on December 6, 2026

- Players and Tournaments share a cancellable summary scan that starts when either tab opens. Players show games, separate White and Black scores, recorded Elo ranges, and activity dates. Tournaments show site, edition, dates, rounds, and game count. **Show games** restricts the Games tab to the exact selected name or tournament edition, with quick filters available within that selection.
- The Games tab sends the selected row's native record to the preview. Opening that row on the Board preserves the Board game when the database selection changes. Both replay the main line from the recorded starting position, including Chess960. Preview and Board replay currently show up to 1,024 plies. The next Board work is variation navigation, annotation, undo, and saving.
- Databases has visible **Open Database** and **Import PGN** controls and remembers recently opened or saved databases. Homebase also accepts a native database folder on its desktop command line. The local `D:\Homebase Databases\2024 Tournament Sample.ocdb` contains 4,319 games, 1,056 players, and five tournament editions from four PGNs already in `D:\tournaments`.

Release measurements on the same 16-thread Windows workstation, with warm caches and medians of three runs. The preview measurement is the median of 25 selected games in each run and covers opening and replay in the core.

| Workload | Full Super Cuba, 228,707 games | Synthetic fixture, 12.9 million games |
| --- | ---: | ---: |
| Build both summaries | 0.16 s | 1.67 s |
| Open one tournament's game selection | 0.05 s (91 games) | 0.63 s (258,000 games) |
| Open and replay one preview | 0.56 ms | 0.57 ms |

The synthetic catalog matched the expected game, tournament, player, and round counts. The full Cuba archive imported all 228,707 games. An independent scan of its native records matched the catalog's 30,277 players, 10,374 tournament editions, and their total game counts. On the separate 129,558-game Cuba prefix, PGN exports from 0.5.0 and 0.6.0 matched by SHA-256 and had median times of 0.71 s and 0.68 s, respectively.

Both Windows presets passed all six checks, and the headless Release build passed all three. `build/installer/HomebaseSetup-0.6.0.exe` upgraded `D:\Homebase` in place. The installed app and CLI passed without the Qt SDK on `PATH`. Native UI checks covered reopening the sample from the Start-launched Databases window, opening a selected player's or tournament's games, and replaying a game in the preview and the separate Board window.

## 0.7.0 Board, Clipbase, and player names

- Workspace windows start maximized with Windows title bars and status bars. F11 toggles fullscreen. Dock content and file dialogs use the shared dark theme.
- The square Board and Game Preview draw the Merida SVGs on muted blue squares with a border and coordinates on all four sides. Legal drops replay the recorded move or start a temporary analysis line. The main line wraps as clickable inline notation. The Board status bar shows whose turn it is. The Survey tab shows weighted continuations from a Polyglot book for the chosen standard-chess position and exports them as PGN.
- PGN import opens the Games tab in Clipbase. **Remove from List** clears the recent entry. **Delete Database** confirms the folder path, sends the saved database to the Recycle Bin, and moves the browser to Clipbase if it was showing that database.
- **Export Name Template** lists the recorded aliases in an editable UTF-8 TSV with family, given, particle, and suffix fields. **Normalize Player Names** accepts TSV or a packed binary file and replaces exact mapped White and Black tags while writing a new database. The original remains available.

Release measurements on the 16-thread Windows workstation used 250,000 synthetic games with 500,000 distinct aliases. Medians of three runs were 1.20 s to pack the TSV, 1.04 s to normalize directly from TSV, and 0.72 s to normalize from the packed file. The TSV occupied 18,000,035 bytes and the binary occupied 17,500,012 bytes. Every run replaced all 500,000 name tags. The three files in each resulting native database matched between the two inputs by SHA-256. The full 228,707-game Super Cuba fixture still returned 30,277 players and 10,374 tournament editions. A preview opened and replayed in 0.65 ms across three runs, each measuring 25 games.

Both Windows presets passed all six checks and the headless Release build passed all three. A native Board check dragged e2 to e4 and restored the recorded line. A Qt integration probe verified wrapping at a reduced width, jumping to a move by clicking its notation, looking up the Board position in a book from the Windows Polyglot tool, and exporting the survey as PGN. `build/installer/HomebaseSetup-0.7.0.exe` upgraded `D:\Homebase` in place. The installed app passed its Windows startup and fullscreen restoration checks with the Qt SDK off `PATH` and launched through the Homebase Start shortcut.

## 0.7.1 Automatic player-name normalization

**Normalize Player Names** loads the bundled Scid spelling list and asks for the destination `.ocdb` copy. The list contains 724,730 exact aliases from the April 2021 data and unambiguous spelling forms derived from it. **Tools → Normalize with Custom List** accepts an edited TSV or packed `.bin`.

Release normalized 43,281 name tags across the 228,707-game Super Cuba fixture in a median of 1.24 s over three runs on the 16-thread Windows workstation. A second pass over the normalized output changed zero tags and produced identical hashes for `header.bin`, `games.idx`, and `moves.dat`.

Debug and Release passed all six checks, and headless Release passed all three. `build/installer/HomebaseSetup-0.7.1.exe` upgraded `D:\Homebase`. The installed app passed a native startup check without the Qt SDK on `PATH`. Launched from Start, the installed app went straight to the save dialog and opened the normalized copy with both player tags corrected.

## 0.8.0 Board editing and database saves

- The Board loads the complete move tree. **Continuations** selects a line at each fork. Enter moves by dragging pieces, then use **Game** to promote, demote or delete a line. **Annotations** edits move and starting-position comments and NAGs. Undo and redo work across saves. Closing the Board or opening another game prompts before discarding unsaved edits.
- **Save Game** publishes a complete game record in the `.ocdb` folder's `edits` subfolder. Game previews, lists, copies and PGN exports show the edited record. Back up the entire `.ocdb` folder. Homebase versions before 0.8.0 read the original base records.
- Release opened one game in the 12.9-million-game synthetic fixture in a median of 0.59 ms and saved it in 99 ms, including the file flush, over seven runs on the 16-thread Windows workstation. Two concurrent saves of that game published one complete edit from competing copies. The save also recovered an interrupted staging file.
- Four Release exports of the 228,707-game unedited Super Cuba fixture produced identical SHA-256 hashes under 0.7.1 and 0.8.0. Median elapsed times were 1.20 s and 0.96 s, respectively.
- Debug and Release passed all six checks, and headless Release passed all three. `build/installer/HomebaseSetup-0.8.0.exe` upgraded `D:\Homebase` and passed a native startup check without the Qt SDK on `PATH`. In the app launched from Start, a nested variation accepted a dragged move, a comment and a NAG. Undo, redo, save and the unsaved-edits prompt worked. PGN export confirmed the edited variation and identical text for the neighboring game.

## 0.9.0 Stockfish analysis

- The Board runs the bundled Stockfish 19 as a UCI child process. The Analysis dock displays one to eight principal variations, depth, and nodes per second. The evaluation bar displays the live or saved position score from White’s perspective.
- **Analyze Game and Save** scores each position on the main line and compares the recorded move with the best move at the chosen depth. It saves PGN evaluations and move-quality NAGs as a single undoable edit. Reanalysis replaces Homebase’s prior marks. Cancellation and a change to the game during analysis leave the database untouched.
- Release measurements on the 16-thread Windows workstation used two Stockfish threads. The median of three process runs was 466 ms to publish the first three starting-position PVs, 90 ms to publish three PVs after advancing one move, and 4.49 s to analyze 84 positions at depth 12 in game 101 of the 228,707-game Super Cuba fixture. Batch timing covers engine startup, best-move searches, and searches restricted to the recorded move where needed.
- Debug and Release passed all six checks with real Stockfish and Polyglot binaries. Headless Release passed all three checks. `build/installer/HomebaseSetup-0.9.0.exe` upgraded `D:\Homebase` and includes the pinned engine, license, source, and matching NNUE network. In the Start-launched app, the bundled engine updated three PVs and the evaluation bar after a move. At depth 14, full-game analysis saved five evaluations and the blunder NAG in the checkmate fixture. PGN export preserved the existing comment, variation, and neighboring game.

## 0.10.0 Engine tournaments and Board layout

- **Engine Tournaments** runs paired round robins with bundled fastchess 1.8.3-alpha and local UCI engines. The window shows games as they start and finish, plus standings by points. Completed games enter Clipbase in batches without switching the active window. A run folder preserves the completed PGN, original PGN, structured events, and log. Stopping fastchess ends its engine children and retains complete PGN records.
- The Board has a left Explorer dock with clickable nested variations. Notation opens wider on the right. Analysis and Annotations share the lower part of the same sidebar, returning the full central height to the board. The docks remain resizable.
- A Release benchmark ran six paired games among three Stockfish 19 instances on the 16-thread Windows workstation, using two concurrent games at `0.25+0.02`. Across three runs, the median first-result time was 2.69 s, the median first Clipbase import followed the first result by 244 ms, and the median time to import all six was 10.16 s.
- Debug and Release passed all six checks, including a three-engine tournament and a stopped run with completed games. Headless Release passed all three checks. The app smoke check verifies that the restored tournament window keeps the results readable at 1,024 × 680.
- The Start-launched app completed a four-game tournament at `10+0.1`. Clipbase received the first result while the Board stayed active, and all four games appeared at completion. On the Board, the Explorer jumped to `1...Nf6` in a nested variation, and the Analysis tab displayed three live Stockfish lines and updated the evaluation bar.
- `build/installer/HomebaseSetup-0.10.0.exe` upgraded `D:\Homebase`. The installed app passed the native smoke check without the Qt SDK, and the installed fastchess executable matched the pinned upstream binary.

## 0.11.0 Syzygy tablebases

- The Board’s **Syzygy** tab shows the result of each legal move for the side to move. Probing uses local files and the position clock. Positions with more than seven pieces or remaining castling rights are outside coverage. A row is unavailable when its outcome requires missing files.
- **Manage Tablebases** uses a chosen local folder. It shows file status and sizes, selects the files reachable from the current material after captures and promotions, and offers downloads, refresh, and deletion. The downloader publishes files only after size and SHA-256 verification. Cancelling keeps files already verified.
- Release measured a 136.9 ms median to open a folder of 12 files and score 23 moves in `KQvK` after clearing the probe cache, over seven runs on the 16-thread Windows workstation. With files mapped, the medians over 1,001 runs were 0.053 ms for `KQvK` and 0.006 ms for the one-move `KRvK` position.
- Debug and Release passed all six checks with real local Syzygy files in a Unicode folder and a live HTTPS download. The tests checked 50-move outcomes, underpromotion, losing replies, missing data, checksum rejection, and cancellation. Headless Release passed all three checks.
- `build/installer/HomebaseSetup-0.11.0.exe` upgraded `D:\Homebase` and passed the native smoke check without the Qt SDK. The Start-launched Board downloaded both `KQvK` files through the installed Schannel plugin, scored all 23 legal moves, showed a losing reply after `Qb1`, and returned to the initial position with Undo. The two verified files remain in Homebase's default tablebase folder.

## 0.12.0 Opening tree and position search

- The Board's **Opening Tree** tab shows the moves played from the current position in the active database or Clipbase, with results and White's score. **Play Move** follows or adds the move on the Board. **Show Games** opens the matching games in the Games tab, where the quick filters and sorting apply within them. A game opened from that list starts at the position. `ocdb-cli position` prints the same statistics for a FEN.
- Search covers main lines, includes transpositions, and counts a game once at its first visit. A session index of position signatures narrows the search, and each candidate is replayed to confirm it. The index is not saved. Sources above 4,194,304 games exceed its 256 MB limit and are replayed directly.
- Replay during a scan reuses its board and reads only the setup tags, and stops when the remaining pieces or home-rank pawns rule out the target. On the 12.8-million-game source this reduced opening searches from 16–19 s to about 2 s.

Release measurements on the 16-thread Windows workstation, with warm caches and medians of three runs. The two larger sources repeat the 228,707-game Super Cuba database 16 and 56 times.

| Workload | 228,707 games | 3.66 million games | 12.8 million games |
| --- | ---: | ---: | ---: |
| Build the index | 0.21 s | 3.50 s | over the limit |
| Search the starting position | 43 ms | 0.53 s | 1.92 s |
| Search 1.e4 c5 (25% of games) | 32 ms | 0.31 s | 2.12 s |
| Search the Najdorf after 5...a6 | 20 ms | 0.17 s | 2.37 s |
| Search a position in 24 of 228,707 games | 14 ms | 0.11 s | 2.05 s |

A rook ending, which the early stop does not help, took 0.24 s at 3.66 million games and 7.3 s at 12.8 million in single runs.

For 400 positions sampled from the Super Cuba database, the searches before and after the replay change returned identical games and statistics, and each result included the sampled game. pgn-extract 26-05 found the same number of games for five positions in the exported PGN, and its result totals differed only by the games that ended in the position.

Debug and Release passed all six checks, and headless Release passed all three.

`HomebaseSetup.exe` in the project root upgraded `D:\Homebase` to 0.12.0. The installed app passed its native smoke check without the Qt SDK on `PATH`, which follows a move in the tree and opens the matching games, and it launched from Start. The Opening Tree layout was checked in offscreen renders of the Release build with the Super Cuba database.

## 0.13.0 Saved position index

- The position index is saved as `positions.idx` in the database folder, at 64 bytes per game. The Opening Tree builds it once for a database of 16,384 games or more and opens it in later sessions. `ocdb-cli index-positions` builds it in advance, and `ocdb-cli position` uses it when present.
- The index describes the base records, which never change. Searches replay edited games, so saving a game no longer rebuilds the index. A truncated index, or one from another database or format version, is rebuilt. When the folder cannot be written, the index stays in memory for the session.
- The 4,194,304-game limit now applies only to an index held in memory.

Release measurements on the 16-thread Windows workstation, with warm caches and medians of three runs. The larger databases repeat the Super Cuba records 16 and 56 times in one `.ocdb` folder. Searches list the saved index first, then a full replay without it.

| Workload | 228,707 games | 3.66 million games | 12.8 million games |
| --- | ---: | ---: | ---: |
| Build and save the index | 0.80 s | 5.64 s | 19.0 s |
| Open the saved index | 1.6 ms | 1.0 ms | 1.3 ms |
| Index size | 15 MB | 234 MB | 820 MB |
| Search the starting position | 49 / 42 ms | 0.71 / 0.67 s | 2.44 / 1.97 s |
| Search 1.e4 c5 | 35 / 46 ms | 0.50 / 0.67 s | 1.66 / 2.00 s |
| Search the Najdorf after 5...a6 | 26 / 44 ms | 0.30 / 0.78 s | 1.02 / 2.28 s |
| Search a position in 24 of 228,707 games | 23 / 42 ms | 0.22 / 0.70 s | 0.75 / 2.03 s |
| Search a rook ending | 31 / 138 ms | 0.29 / 2.12 s | 1.03 / 6.05 s |

Reading the index from disk added about 8 ms per search at 228,707 games and 45 ms at 3.66 million, compared with the same index in memory. Every search in the table and 400 positions sampled from the Super Cuba database returned the same games and statistics with and without the index.

Debug and Release passed all six checks, and headless Release passed all three. `HomebaseSetup.exe` in the project root upgraded `D:\Homebase` to 0.13.0. With the Qt SDK off `PATH`, the installed CLI built and used an index for the Super Cuba database, the installed app passed its native smoke check, and it launched from Start.

Phase 6 is complete.

## 0.14.0 PGN Tools

The PGN Tools window runs pgn-extract on PGN files and `.ocdb` databases. It filters by player, event, ECO code, result, years, ratings and length, cleans the games, and writes one file or splits them by number of games or ECO code. A single output file can be imported into Clipbase.

Checks with pgn-extract 26-05 found these behaviors, which the integration handles:

- It exits with code 0 after leaving out games it cannot read. The window states how many were left out, and the problems are saved as a report.
- Its duplicate check compares only the moves. In the first 74,602 games of the TWIC collection, 527 of the 2,963 repeated games were between different players, and 362 of those had no moves. Repeated games go to a separate file and are never only deleted.
- `Date <= "2005"` leaves out the games dated within 2005, and equal `--minmoves` and `--maxmoves` values ignore the maximum.
- Names match by exact bytes, so text filters are written in UTF-8 and Windows-1252.
- It notes every source path longer than the output line as a problem. The report leaves those notes out.

Versions 24-11 and 25-01 have no `--summary` option and are refused with a message. Version 26-08 is the current release and has not been tested. pgn-extract is not in the installer.

Single Release runs on the 16-thread Windows workstation, with the 3.2 GB `twic_collection.pgn` (3,634,723 games) on the same drive as the output:

| Workload | Time | Games written |
| --- | ---: | ---: |
| Copy every game | 729 s | 3,634,508 |
| Move repeated games to a separate file | 722 s | 3,570,613, and 63,895 repeated |
| Keep one player's games | 160 s | 6,772 |

The first two runs left out the same 215 unreadable games. The time is pgn-extract's own: on the first 60 MB it took 13.5 s from the command line and 13.6 s through Homebase, with byte-identical output. Setting ECO codes is much slower. The same 60 MB took 54 s with ECO codes and a split by ECO letter. The GUI thread was never blocked for more than 20 ms. Counting and checking the 3.3 GB output took about 6 s.

Debug and Release passed all six checks, including the pgn-extract integration test with `OCDB_TEST_PGN_EXTRACT` set, and headless Release passed all three. `HomebaseSetup.exe` in the project root upgraded `D:\Homebase` to 0.14.0. The installed app passed its native smoke check with the Qt SDK off `PATH` and launched from Start.

## 0.15.0 Ratings

The Ratings tab in the Database window rates the listed games with Ordo, so the Games filter selects what is rated. It supports an average or a fixed player, a minimum number of games, error margins from simulations, and CSV export.

Checks with Ordo 1.0 and 1.2.6 found these behaviors, which the integration handles:

- Ordo needs every player connected to every other through losses and draws. The core finds the largest such group and the tab states what was left out. The core test compares the group with an exhaustive search on random results.
- Ordo 1.0 refuses the connected Super Cuba group as not well connected, and 1.2.6 accepts it. With `-G`, 1.0 gives the same ratings as 1.2.6 for all 16,518 players, so `-G` is always set.
- For each simulation, Ordo draws results again until they connect the players. With many players of one to three games this rarely succeeds. Ten simulations of 21,270 games between 1,937 players did not finish in 100 s. The same event limited to players with 20 games took 6.3 s for 100 simulations. Simulations are therefore off by default, and the minimum number of games applies to the calculation.

Single Release runs on the 16-thread Windows workstation with Ordo 1.2.6:

| Games | Minimum games | Rated | Ratings | Simulations |
| --- | ---: | --- | ---: | ---: |
| Super Cuba, 228,707 | 1 | 16,518 players, 210,245 games | 33.5 s | 100: stopped after 560 s |
| Super Cuba | 20 | 2,736 players, 139,615 games | 6.9 s | 100: 111 s |
| Super Cuba, event "Capablanca in Memoriam" | 10 | 177 players, 1,726 games | 0.1 s | 1,000: 9.6 s |
| TWIC, 3,634,715 | 50 | 14,160 players, 2,532,123 games | 79.6 s | |
| TWIC | 1 | 96,509 players, 3,574,305 games | stopped after 40 min | |

Homebase's own part is small. Collecting the results and finding the group took 0.13 s for Super Cuba and 0.65 s for TWIC. The rest is Ordo's time. The GUI thread was never blocked for more than 38 ms. The TWIC database holds only the names and results of `twic_collection.pgn`, and the TWIC times are from the command line.

Debug and Release passed all six checks, including the Ordo and pgn-extract integration tests with `OCDB_TEST_ORDO` and `OCDB_TEST_PGN_EXTRACT` set, and headless Release passed all three. The Ordo test passed with both 1.0 and 1.2.6. `HomebaseSetup.exe` in the project root upgraded `D:\Homebase` to 0.15.0. The installed app passed its native smoke check with the Qt SDK off `PATH` and launched from Start. The Ratings tab was checked in offscreen renders and by tests, not by hand in the installed app.

Ordo is not in the installer. `--show-all-windows` now opens PGN Tools too.

## 0.16.0 Notation views and crosstables

The Board's Text tab shows the selected line, the full game with its variations, or a score sheet. The Database window has a Crosstable tab that uses the listed games, with a column for each opponent or each round, and the Tournaments tab opens the crosstable of an event.

Release timings on the 16-thread workstation, from the request to the finished table:

| Games | Players | Time |
| --- | --- | --- |
| Super Cuba, 228,707 games, refused as too many players | more than 2,000 | 11 ms |
| Super Cuba filtered to "Capablanca in Memoriam", 6,343 games, including the filter | 1,247 | 77 ms |
| The same games by opponent, 1,247 columns | 1,247 | 17 ms |
| 2024 Olympiad, 4,048 games | 928 | 30 ms |

The longest gap between GUI events was 24 ms. Copying the 1,247-column table took 94 ms on the GUI thread.

The notation was measured on a generated game with 49,200 moves in 400 variations. Changing to the full game took 65 ms, including flattening the tree, and a new move took 26 ms. Stepping through the 400-move main line in the selected-line view averaged 1.9 ms, with a longest step of 17 ms. In a 41-move game from Super Cuba, a step averaged under 1 ms in all three views.

Debug and Release passed all six checks, including the Ordo and pgn-extract integration tests, and headless Release passed all three. `HomebaseSetup.exe` in the project root upgraded `D:\Homebase` from 0.15.0 to 0.16.0. The installed app passed its native smoke check with the Qt SDK off `PATH` and launched from Start. The new views were checked in offscreen renders and by tests, not by hand in the installed app.

Phase 7 is complete.

## 0.17.0 PGN Source

The PGN Source window edits PGN files in place. The decisions behind it and what is not built yet are in `docs/architecture.md` under "PGN source editing". The CLI has two new commands: `check-pgn` and `change-pgn-tag`.

Release timings on the 16-thread workstation, in the window, with the files in the system cache:

| Step | TWIC collection, 3,212,392,115 bytes, 3,634,715 games | Super Cuba, 231,502,877 bytes, 228,707 games |
| --- | --- | --- |
| First game open | 0.14 s | 0.13 s |
| All games indexed | 1.4 s | 0.2 s |
| Filter by two words | 41 ms | 7 ms |
| Sort by White / by date | 176 ms / 63 ms | 27 ms / 13 ms |
| List the players, limited to "carlsen" | 145 ms | 40 ms |
| Change a player's name | 20 ms (6,719 games) | |
| Check every game | 7.6 s (96 games with problems) | 0.5 s (none) |
| Memory | 211 MB | 36 MB |

- The longest gap between GUI events was 111 ms, while the TWIC collection opened, and 19 ms or less in the later steps.
- A move played on the board took 4 ms on average and 7 ms at most. A typed character took 2 to 4 ms. In a generated game of 1 MB the longest pause after typing was 57 ms, and opening it took 1.4 s on a worker.
- Saving the changed TWIC collection to the D: hard disk took 53 s. That disk writes about 72 MB/s. The result was identical to the same replacement made with `sed`. Saving Super Cuba to the SSD without changes took 0.5 s and gave an identical file.
- 66,000 random moves, comments, symbols and deletions in 6,000 games from two files all read back correctly, and undoing them restored the original bytes.
- The importer now shares its tokenizer with the editor. In 30 alternating imports of Super Cuba the median was 849 ms, against 833 ms for 0.16.0. Single runs vary by about 10 percent.

Debug and Release passed all six checks, including the Ordo and pgn-extract integration tests, and headless Release passed all three. `HomebaseSetup.exe` in the project root upgraded `D:\Homebase` from 0.16.0 to 0.17.0. The installed app passed its native smoke check with the Qt SDK off `PATH` and launched from Start. The window was checked in offscreen renders and by tests, not by hand in the installed app. Files over 10 GB were not tested; the largest was 3.2 GB.

## 0.18.0 Hardening

Databases can be checked, compacted and copied without their damaged games. Unsaved work survives a crash, a restart of Windows and an upgrade. The design is in `docs/architecture.md` under "Integrity and recovery". The CLI has three new commands: `check`, `compact` and `copy-readable`. The storage format stays at version 1, with the new optional file `checksums.bin`.

Release timings on the 16-thread workstation, with the databases on the D: hard disk and warm file caches. TWIC is the collection used for 0.17.0 without its 96 unreadable games.

| Step | TWIC, 3,634,619 games | Super Cuba, 228,707 games |
| --- | --- | --- |
| Check a database | 4.5 to 4.9 s | 0.29 to 0.41 s |
| Sort without saved edits | 0.5 s | 80 ms |
| Sort with saved edits | 0.97 to 1.8 s (10,000 edits) | 0.29 s (5,000 edits) |
| Sort after compaction | 0.51 to 0.57 s | 80 ms |
| Compact | 40 s (10,000 edits) | 8.2 s (5,000 edits) |
| Copy the readable games | 39 s | 4.2 s |

Compared with 0.17.0:

- Five alternating imports of Super Cuba with the CLI took 0.86 to 1.06 s, against 0.87 to 2.35 s. Exports took 0.86 to 1.01 s, against 0.92 to 1.08 s.
- TWIC imports vary with the hard disk: 15.0 to 19.0 s in four runs, against 12.1 to 17.8 s. On the SSD, three of four pairs were within 0.3 s of each other, at about 12 s. One 0.18.0 run took 35 s, with no cause found; that drive had under 3 GB free.
- Work that is flushed to the disk before it counts as finished takes longer. Writing the Super Cuba database took 3.5 to 4.1 s with the flush and 0.9 s without it, and the PGN export 7.2 to 7.8 s instead of about 1 s. This applies to saving and exporting Clipbase, normalizing names and compaction, not to imports or the CLI's `export`.

Checks:

- Simulated read errors during a sort, a filter and a position search on TWIC each gave an error message, and the next sort worked.
- The Release build was killed, ended with the messages that Windows sends when a session ends, and left running after a cancelled shutdown, each time with Clipbase games, an edited Board game and PGN edits. All of the work could be restored after the first two, and the app behaved normally after the third. Windows itself was not restarted, and power was not cut.
- `installer\test-upgrade.ps1` upgraded 0.17.0 to 0.18.0 while the app was open, then reinstalled over an app with unsaved work. Setup closed the app, the new version offered the work again, and uninstalling kept settings and data. 0.17.0 and earlier do not keep unsaved work, so save it before the first upgrade to 0.18.0.
- The check report was viewed in the built app with a database that had three damaged games.

Debug and Release passed all six checks and headless Release passed all three. `HomebaseSetup.exe` in the project root upgraded `D:\Homebase` from 0.17.0 to 0.18.0. The installed app passed its native smoke check with the Qt SDK off `PATH`, launched from Start and closed normally.

Phase 9 is complete.
