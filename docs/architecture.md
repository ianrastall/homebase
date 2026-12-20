# Open Chess Database architecture

Homebase brings the database, Board, and engine tournament workflows into one offline-first workspace. The native database is a versioned binary format. PGN is the exchange format for import, export, and compatible external tools.

## Build and boundaries

| Target | Links | Responsibility |
| --- | --- | --- |
| `chesscore` | Standard library and chess-library | Chess rules, game tree, PGN, binary database, indexes, search, UCI parsing, and cancellable work |
| `chesscore_c` | `chesscore` | Versioned C ABI for consumers outside this repository |
| `cli` | `chesscore` | `ocdb-cli` for headless database operations and benchmarks |
| `services` | `chesscore`, Qt Core, Qt Network | External process jobs and user-initiated Syzygy downloads |
| `viewmodels` | `chesscore`, Qt Core and Gui | QObject state and commands, item models, and undo |
| `app` | `viewmodels`, `services`, `titania::ui_docking`, Qt Widgets and Svg | Seven independent top-level dark desktop windows |

The desktop links the C++ model through the view models. External consumers use the C ABI. Core owns database file access, and services will own process launch. Disk I/O and long jobs will run off the GUI thread. The format and ABI are independently versioned.

The supported desktop platform is Windows 10 version 1809 or later and Windows 11 x64. Inno Setup, through `titania-ui`, installs Homebase for one user (preferring `D:\Homebase`) and creates a Start shortcut. The Windows process and shortcut share the `Homebase.OpenChessDb` application ID for taskbar grouping and pinning.

## Workspace

- **Databases** is the session entry point for locations, Clipbase, and running jobs. It checks and compacts databases, copies the readable games of a damaged one, and offers the work of a session that ended early.
- **Database** shows saved `.ocdb` folders and Clipbase. The Games tab reads bounded pages, supports configurable columns, and filters by player, event, and year. Sorting applies to all current results. The Players and Tournaments tabs compute summaries on demand and open the exact games for a selected player or tournament edition. The Crosstable tab shows the standings and results of the listed games. The Ratings tab rates them with Ordo. The Game Preview dock replays the selected game's main line.
- **Clipbase** is the temporary binary database workspace. Imported batches retain source order. Save combines batches into a new database without replaying moves. Export produces PGN from all current batches.
- **Board** opens the complete move tree with three notation views: the selected line, the full game with its variations, and a score sheet. Continuation choices appear at each fork. Legal drops follow recorded moves or add moves to the tree. The Game and Annotations menus edit variations, comments and NAGs. Undo, redo and the saved-state indicator use a `QUndoStack`. Save updates the opened game on a worker. The Opening Tree tab summarizes the moves played from the Board position in the active database or Clipbase and opens the matching games. The Survey tab looks up the selected standard-chess position in a Polyglot book and exports PGN surveys through the Opening Books service.
- **Engine Tournaments** runs bundled fastchess as a child process. The setup defines participants, paired round-robin rounds, clocks and concurrency. Structured events drive live games and standings. Completed PGN records are copied to the run archive and queued for background import into Clipbase.
- **Opening Books** looks up standard Polyglot positions by key and traverses book moves for PGN survey export. Services run Polyglot's `make-book` command through `QProcess` and publish the result only when the tool succeeds.
- **PGN Tools** filters, cleans, joins and splits PGN files and databases with pgn-extract. The output is a new PGN file or folder, which can then be imported into Clipbase.
- **PGN Source** edits a PGN file of any size in place. It lists the games, shows one game as text beside a board that follows it, changes tag values across games, and checks the file with the importer's rules.

Navigation opens one maximized shell of each type with a native title bar and a status bar. F11 toggles fullscreen. Saved databases and Board windows will become keyed to the open database and game as their data workflows arrive. The theme, accent, Settings window, About and dock styling come from `titania-ui` and are application-wide. Settings live under `HKCU\Software\Titania\Homebase`. The first 0.4.0 start copies them from the 0.3.0 location, `HKCU\Software\Homebase\Homebase`.

## Storage and engines

An `.ocdb` database will contain memory-mapped indexes and append-only game and name data. Keep fixed-width searchable header fields separate from variable-length game bodies. Benchmark an explicit two-byte move encoding against a legal-move ordinal encoding before freezing the format. Preserve Chess960, custom starting positions, variations, comments, NAGs, markers, and additional PGN tags. Recovery relies on complete new files that replace the old ones, as described under "Integrity and recovery", so there is no journal.

The importer reads PGN in 1 MiB blocks and cuts it at game boundaries into batches of 256 games or about 2 MiB. A light scanner tracks comments, tag values, escape lines, variation depth, and result tokens to find where each game begins, as the full tokenizer would. Worker threads tokenize each batch to retain NAGs, line comments, and result markers, and the pinned chess-library handles SAN and legal move replay. Batches are serialized in source order, and progress reports committed batches and their input byte positions. Move records are two-byte little-endian words with explicit source, destination, and promotion or castling fields. Separate codes represent comments, variations, and ChessBase-style analysis null moves. En passant uses the replayed position. The index stores 64-bit body offsets and lengths, and the header stores a prototype version, game count, and body file size. Import writes a sibling `.importing` directory and publishes it after all files close successfully. Export restores chess content in normalized PGN form. Workers format batches of games into memory, and the writer emits them in database order.

The games list reads version 1 databases directly. On Windows, filter, sort, and summary jobs map the index and game bodies and scan slices in parallel. Filtering retains matching ingestion ordinals. Sorting merges slice dictionaries and groups the selected games by distinct column value. The view model retains the selection and order and reads only the requested page. Reversing the sort reuses the order and preserves ingestion order within ties. The table shows stored header values and derives main-line ply counts and Chess960 starting numbers when it has the required data.

Summary scans are lazy and shared by Players and Tournaments for the current source. Players use the recorded player name as their identity. Tournaments use the event, site, and edition, with the game year as a fallback for a missing `EventDate`. Round counts combine labels such as `2.10` and `2.11` under round 2. Games pages retain source references so the preview loads the selected record after any sort or filter. Preview replay is capped at 1,024 plies and retains positions for navigation. Storage stays on format version 1.

Position search replays main lines in parallel and compares the complete position, so transpositions match and castling rights, en passant and side to move count. A game stops replaying once it has fewer pieces, pawns or home-rank pawns than the target, which keeps opening searches short. `PositionIndex` holds a 512-bit signature of each game's positions and skips games that cannot match. Every candidate is still replayed, so a signature collision costs time and never a wrong result. The Opening Tree opens or builds the index on a worker at first use. It keeps up to eight recent results and discards them when the source changes or an edited game is saved.

Each database keeps its signatures in `positions.idx`: a 32-byte header, then 64 bytes per base record in database order. Base records never change after an import publishes them, so the index stays valid for the life of the folder. It ignores saved edits, and searches always replay the edited games. The header holds a version, the game count and a fingerprint. The fingerprint samples `games.idx` and `moves.dat` and includes the position keys of fixed positions, so an index from another database or from a rules library with different keys is rebuilt. A build writes one block of 1,048,576 games at a time to `positions.pending` under a lock, flushes it, and renames it over the target. Searches read the file in small blocks and hold no handle between searches. When the folder cannot be written, the signatures stay in memory for the session, up to 256 MB in total. Sources under 16,384 games are searched without an index.

Player names change only through an explicit normalization job. A UTF-8 TSV stores the recorded alias and its family, given, particle and suffix fields. The CLI can pack aliases and their canonical PGN spellings into a versioned binary lookup file. Normalization streams a new database by replacing only mapped White and Black tags and copying the remaining record bytes.

Stockfish runs in a separate process on a worker. The Board publishes live UCI lines at most about 14 times per second and rejects updates from earlier positions. Full-game analysis searches every position on the main line and evaluates a played move at the same depth when it differs from the best move. The job applies its results as one undo command and saves the game through the Board’s normal save path. Cancelled analysis leaves the game untouched.

Fastchess runs off the GUI thread in a process group that contains its engine children. Its versioned event stream supplies state and results. Only complete, result-bearing PGN records enter Clipbase, and the run folder remains available after a stop or import failure.

Crosstables read the listed games' headers in parallel and build only while their tab is open. A list of more than 2,000 players is refused early in the scan. The table model formats cells from one result list per player, so an opponent matrix does not allocate its empty cells. Opening a result uses the game's ingestion ordinal and the same path to the Board as the Games tab.

The full-game notation flattens the move tree into reading order with an explicit stack, once per change to the tree. The view lays out 256 moves at a time, and stepping within a part moves only the highlight.

Ratings scan the displayed games' headers in parallel and number the players, so names never reach Ordo. A strongly connected components pass over the results (a loss leads to the winner, a draw both ways) keeps the group with the most games. The minimum number of games and this rule repeat until neither removes a game. Every set sent to Ordo is therefore solvable, and `-G` turns off Ordo's own check, because the one in 1.0 wrongly refuses some large sets. A first run supplies the ratings. A second run adds error margins from simulations, with its progress read from Ordo's output. Opening another database clears the result.

pgn-extract runs through `QProcess` in a staging folder beside the output. A worker exports database inputs to PGN and gives files with non-ASCII names a hard link or a copy, because pgn-extract opens files by their ANSI names. Text filters are written in UTF-8 and Windows-1252, year ranges end where the next year starts, and move limits are passed as plies, because each has a case where pgn-extract would otherwise drop games or ignore a limit. pgn-extract exits with code 0 after skipping unreadable games and treats any two games with the same moves as duplicates. Homebase therefore keeps its log as a report and its duplicates as a file. Before publishing, a worker counts the games written and compares them with the totals in the log, so truncated output is discarded. The files are renamed into place and never replace existing ones.

The Board lists legal moves from the chess core and evaluates them with the local Fathom probe. The Board schedules probes on a latest-position worker and caches Fathom’s mapped files until the folder changes or refreshes. Root DTZ data accounts for the position clock. A zeroing move can use the successor’s WDL data alone. The downloader streams one file at a time over HTTPS into a staged file and publishes it after the catalog’s size and SHA-256 match. Folder refresh and deletion run off the UI thread and reopen the probe after changing files.

### Board saves

Legacy databases open directly. Each edited game is stored as a complete native record in `edits/<ordinal>.bin` inside the database. A save takes a per-game lock, checks that the current record matches the one loaded by the editor, flushes a staged replacement and atomically publishes it. Readers use the published edit when present. Copies, normalization and PGN exports consume the current records. Save conflicts leave the editor dirty and preserve the version already on disk.

### Integrity and recovery

- **Checksums.** New databases have a `checksums.bin` with one XXH64 value for `games.idx` and one for each 1 MiB block of `moves.dat`. The format stays at version 1, and older databases open without the file. The first check that finds no problem adds it.
- **Check.** `check_database` reads every record, replays its moves and compares the checksums, in parallel. It reports the games in a block that changed, and the games that cannot be read. It also verifies edited games and the header of the position index, and removes an index that does not belong to the database.
- **Copy of readable games.** `salvage_database` writes a new database from the games that still read. When an edited record is damaged it uses the game from before the edit.
- **Compaction.** Each edited game costs a file and a separate read in every scan. `compact_database` writes a complete new database at `<name>.compacting`, reads it back, moves the folder to `<name>.before-compaction`, gives the new one its name and deletes the old one. Board saves wait meanwhile. If the app stops between these steps, the next access to the database finishes or undoes them. Games keep their numbers.
- **Staging.** Every job writes to a name beside its target and renames it at the end. The names are fixed and each has a lock file that Windows deletes when its process ends, so the next job on that target removes what a crashed one left. pgn-extract and Polyglot jobs remove abandoned staging folders in the same way.
- **Flushing.** Files are flushed to the disk before they get their name when they can become the only copy: Board saves, saved or exported Clipbase games, PGN Source saves, normalized databases and compaction. PGN imports and the CLI's `export` are not flushed, because their source remains and the wait is several times longer than the work.
- **Read errors.** A mapped file on a failing disk or a disconnected share raises a structured exception. The core compiles with `/EHa` and turns it into an error message in `ReadMapping` users.
- **Sessions.** Each run of the app has a locked folder under `%LOCALAPPDATA%\Titania\Homebase\sessions` with the Clipbase batches, the unsaved Board game and the unsaved edits of PGN Source. The Board game is encoded one second after a change, and less often when that takes long, up to a minute for a very large game. A worker writes the files. A normal exit deletes the folder. A folder without a running owner means that the app ended early, and the Databases window offers its contents. When Windows or Setup ends the app, it keeps the folder and skips the questions about unsaved work.
- **Conflicts on restore.** A Board game whose record has changed since goes to the end of Clipbase. PGN edits whose file has changed go to a PGN file in `%LOCALAPPDATA%\Titania\Homebase\recovered`, which opens in PGN Source.

## Build phases

1. **Skeleton** — repository, presets, six targets, versioned C boundary, four navigable shells, and smoke tests.
2. **Core data** — game tree, PGN and compressed PGN import, database read/write, reopen, round-trip export, and measured corpus throughput.
3. **Database window** — virtual games table, sorting, filters, players, tournaments, preview.
4. **Board window** — board, notation, variations, annotations, undo, saving.
5. **Engines** — Stockfish analysis, fastchess tournaments, Syzygy probing and download management.
6. **Positions** — position index, exact search, opening tree, cached statistics.
7. **Tools and views** — pgn-extract and Ordo integrations, notation views, and crosstables.
8. **PGN source** — editing PGN files in place: index, source editor, board, tag changes, check, and saving.
9. **Hardening** — integrity checks, compaction, crash recovery, and installer upgrades.

## PGN source editing

Decided 9 December 2026: editing PGN files as text belongs in Homebase. The planned standalone PGN editor (Jupiter Edit's EditPGN, later JupiterPGN) will not be built; the other Jupiter editors are planned in `D:\titania\jupiter-shared\docs\plan.md`.

Decided 20 December 2026, with the first version in 0.17.0:

- **The core is C++ in `chesscore`.** The behavior of Jupiter Edit's `core\pgn` was rewritten instead of linked as Rust. The source editor and the importer then share one tokenizer and one rules library (the pinned chess-library), so a game that imports also edits without a problem, and the build needs no second compiler.
- **The editor is a `QPlainTextEdit`** on a `QTextDocument` that the view model owns. Only one game is in the editor at a time, so the text is small, and screen readers can read it. The Scintilla editor of `jupiter-shared` has neither highlighting nor accessibility yet.
- **The file is read with positional reads instead of a memory map.** A failing disk or share then gives an error message and not a crash, and the file can be replaced by a save. Homebase keeps it open without write sharing: other programs can read it but not change it while its index is in use.

How it works:

- `PgnSource` indexes the file in 8 MiB blocks on worker threads. Each game takes 48 bytes: its offset and the IDs of ten tag values, which are stored once each. A tag at the start of a line begins a game when moves came before it, and an `Event` tag after an empty line always does, even in an unclosed comment. Workers begin at such a tag, so the result is the same as that of one pass over the file.
- Edits stay in memory until a save. An edited game keeps its bytes outside the changed part, with the file's line breaks and encoding. A character that Windows-1252 lacks turns that game into UTF-8. A tag change across games changes only value IDs, and the tags are written when a game is opened or saved.
- `read_source_game` reads one game with the importer's tokenizer and records where each tag, move, comment and variation is. The board, tag table and annotation commands return text edits from it. They are steps in the undo history of the text. A problem stops these commands and marks the board out of date from that place on. Tags can still be corrected.
- Saving writes the whole file to `<name>.homebase-save` beside it, flushes it and renames it over the original. A cancelled or failed save removes it. New offsets are computed while writing. The file is indexed again only when an edit changed how it divides into games.
- Games of more than 4 MB can be listed, checked and saved, but not opened in the editor.

Not built yet: adding a game, promoting a variation, text search inside games, and tools that write their results into the open file. pgn-extract, Stockfish and Ordo use the saved file through PGN Tools and Clipbase.
