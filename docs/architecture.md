# Open Chess Database architecture

Homebase brings the database, Board, and engine tournament workflows into one offline-first workspace. The native database is a versioned binary format. PGN is the exchange format for import, export, and compatible external tools.

## Build and boundaries

| Target | Links | Responsibility |
| --- | --- | --- |
| `chesscore` | Standard library and chess-library | Chess rules, game tree, PGN, binary database, indexes, search, UCI parsing, and cancellable work |
| `chesscore_c` | `chesscore` | Versioned C ABI for consumers outside this repository |
| `cli` | `chesscore` | `ocdb-cli` for headless database operations and benchmarks |
| `services` | `chesscore`, Qt Core | External process jobs and user-initiated Syzygy downloads |
| `viewmodels` | `chesscore`, Qt Core and Gui | QObject state and commands, item models, and undo |
| `app` | `viewmodels`, `services`, `titania::ui_docking`, Qt Widgets and Svg | Five independent top-level dark desktop windows |

The desktop links the C++ model through the view models. External consumers use the C ABI. Core owns database file access, and services will own process launch. Disk I/O and long jobs will run off the GUI thread. The format and ABI are independently versioned.

The supported desktop platform is Windows 10 version 1809 or later and Windows 11 x64. Inno Setup, through `titania-ui`, installs Homebase for one user (preferring `D:\Homebase`) and creates a Start shortcut. The Windows process and shortcut share the `Homebase.OpenChessDb` application ID for taskbar grouping and pinning.

## Workspace

- **Databases** is the session entry point for locations, Clipbase, and running jobs.
- **Database** shows saved `.ocdb` folders and Clipbase. The games list reads bounded pages, supports configurable columns, and filters by player, event, and year. Sorting applies to all current results.
- **Clipbase** is the temporary binary database workspace. Imported batches retain source order. Save combines batches into a new database without replaying moves. Export produces PGN from all current batches.
- **Board** will show one game with docked notation, annotation, engine analysis, and opening reference panels.
- **Engine Tournaments** will run fastchess as a child process. Its events drive the live view and completed PGNs feed the ordinary importer. Selected tournament games use the same Board window. Ordo rates the stored results.
- **Opening Books** looks up standard Polyglot positions by key and traverses book moves for PGN survey export. Services run Polyglot's `make-book` command through `QProcess` and publish the result only when the tool succeeds.

Navigation opens one shell of each type. Saved databases and Board windows will become keyed to the open database and game as their data workflows arrive. The theme, accent, Settings window, About and dock styling come from `titania-ui` and are application-wide. Settings live under `HKCU\Software\Titania\Homebase`; the first 0.4.0 start copies them from the 0.3.0 location, `HKCU\Software\Homebase\Homebase`, which stays in place.

## Storage and engines

An `.ocdb` database will contain memory-mapped indexes and append-only game and name data. Keep fixed-width searchable header fields separate from variable-length game bodies. Benchmark an explicit two-byte move encoding against a legal-move ordinal encoding before freezing the format. Preserve Chess960, custom starting positions, variations, comments, NAGs, markers, and additional PGN tags. Use a write-ahead journal and commit generations for recovery.

The importer reads PGN in 1 MiB blocks and cuts it at game boundaries into batches of 256 games or about 2 MiB. A light scanner tracks comments, tag values, escape lines, variation depth, and result tokens to find where each game begins, as the full tokenizer would. Worker threads tokenize each batch to retain NAGs, line comments, and result markers, and the pinned chess-library handles SAN and legal move replay. Batches are serialized in source order, and progress reports committed batches and their input byte positions. Move records are two-byte little-endian words with explicit source, destination, and promotion or castling fields. Separate codes represent comments, variations, and ChessBase-style analysis null moves. En passant uses the replayed position. The index stores 64-bit body offsets and lengths, and the header stores a prototype version, game count, and body file size. Import writes a sibling `.importing` directory and publishes it after all files close successfully. Export restores chess content in normalized PGN form. Workers format batches of games into memory, and the writer emits them in database order.

The games list reads version 1 databases directly. On Windows, filter and sort jobs map the index and game bodies and scan slices in parallel. Filtering retains matching ingestion ordinals. Sorting merges slice dictionaries and groups the selected games by distinct column value. The view model retains the selection and order and reads only the requested page. Reversing the sort reuses the order and preserves ingestion order within ties. The table shows stored header values and derives main-line ply counts and Chess960 starting numbers when it has the required data.

Stockfish, fastchess, pgn-extract, and Ordo will run separately from the application. The shared local Syzygy directory will serve Board analysis and engine tournaments. The downloader will use background jobs with progress, cancellation, and verified completion. The Titania snapshot and its binary bundle are tracked separately from the desktop scaffold.

## Build phases

1. **Skeleton** — repository, presets, six targets, versioned C boundary, four navigable shells, and smoke tests.
2. **Core data** — game tree, PGN and compressed PGN import, database read/write, reopen, round-trip export, and measured corpus throughput.
3. **Database window** — virtual games table, sorting, filters, players, tournaments, preview.
4. **Board window** — board, notation, variations, annotations, undo, saving.
5. **Engines** — Stockfish analysis, fastchess tournaments, Syzygy probing and download management.
6. **Positions** — position index, exact search, opening tree, cached statistics.
7. **Tools and views** — pgn-extract and Ordo integrations, notation views, and crosstables.
8. **Hardening** — integrity checks, compaction, crash recovery, and installer upgrades.
