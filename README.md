# Homebase · Open Chess Database

Homebase is a free, open-source desktop workspace for chess databases, game analysis, engine tournaments, opening books, and PGN files. It opens the Databases window. Use **Window** or **Ctrl+1** through **Ctrl+6** to switch windows. Use **View** to reopen closed panels, or `--show-all-windows` to open the full workspace at startup.

## Install and import

Run `HomebaseSetup.exe` on 64-bit Windows 10 (version 1809 or later) or Windows 11. Setup installs for the current user, in `D:\Homebase` when drive D exists and otherwise in `%LOCALAPPDATA%\Programs\Homebase`, and creates a **Homebase** Start-menu shortcut. Upgrades keep the existing folder and your settings. Open that shortcut to launch the app. To keep it on the taskbar, right-click the running Homebase icon and choose **Pin to taskbar**.

In **Databases**, select **Import PGN** and choose a `.pgn` file. The Jobs panel displays the games processed, bytes read, and import rate. Each successful import adds games to the session **Clipbase** and opens its Games tab on the newest page. Choose **File → Save Clipbase as Database** for an `.ocdb` copy or **Export Clipbase as PGN**. Clipbase itself is temporary and closes with Homebase. If Homebase ends early, see [Unsaved work after a crash](#unsaved-work-after-a-crash). **Import PGN with Encoding** lets you select a specific encoding when needed.

The CLI can import directly into a named database and reopen it for PGN export.

```powershell
& "D:\Homebase\ocdb-cli.exe" import games.pgn MyGames.ocdb
& "D:\Homebase\ocdb-cli.exe" export MyGames.ocdb roundtrip.pgn
```

Use `--latin1` for ISO-8859-1 PGNs or `--mixed-encoding` for archives that combine UTF-8 and Windows-1252. Mixed mode interprets bytes outside valid UTF-8 sequences as Windows-1252. The import command accepts `-` as its source for an external binary-safe pipeline. This first import creates a new database. It reports malformed games and leaves the destination unpublished when an import fails. The database format is provisional.

## Browse and sort games

Select **Open Database** and choose an `.ocdb` folder. Databases you open or save appear in the Databases window for quick reopening. Use **File → Show Clipbase** to return to the session's imported games. You can also pass the `.ocdb` folder path to `OpenChessDb.exe` when launching it.

Select a saved database in **Databases**. **Remove from List** removes its recent entry. **Delete Database** asks for confirmation and moves the entire `.ocdb` folder to the Windows Recycle Bin.

In the **Games** pane, enter a player name, an event name, or a four-digit year and select **Apply filters**. A player can match either color. Names match by substring without regard to case, and a game must match every field you fill in. Select **Clear filters** to see all games again.

Click a column header to sort every game in the current results. Click it again to reverse the order. Elo, ply counts, and round numbers sort numerically, and empty values stay at the bottom. Filters and sorts run in the background and can be cancelled. Use the page number to jump within the results.

Open **Players** to see game counts, scores as White and Black, Elo ranges, and first and last game dates. Open **Tournaments** to browse event editions, sites, dates, and round counts. Search the list and choose **Show games** to open the games for the selected row. A tournament edition uses the PGN `EventDate` when available and the game year otherwise.

Select a row in **Games** to replay its main line in **Game Preview**. Double-click a game or choose **Games → Open on Board** to edit it on the larger board. Click moves in the inline notation or use the navigation buttons to step through the selected line. At a branch, choose a move from **Continuations**. **Return to Main Line** takes you back to the main line at the fork. The Board status bar shows whose turn it is. Press **F11** to toggle fullscreen.

Choose how the Board shows the moves with **View** above the notation, or with **View → Notation View**. The choice is remembered.

- **Selected Line** shows the line on the board.
- **Full Game** shows every variation and comment, with each variation indented below the move it replaces. Click any move to go to it. Large games are shown in parts, with **Earlier moves** and **Later moves** at the ends.
- **Score Sheet** lists the selected line in White and Black columns. Point at a move to read its comments.

Drag a piece to enter a legal move. Playing a recorded continuation follows that line. Playing a new move adds a variation or extends the current line. Use the **Game** menu to promote a variation, demote the main continuation at a fork, or delete the line from the selected move. Use **Annotations** to add, edit, and remove comments and numeric annotation glyphs (NAGs). **Edit** provides Undo and Redo.

The **Explorer** lists the main line and nested variations. Select a line to jump to its first position. The wider **Notation** dock shares the right sidebar with **Analysis** and **Annotations**. Drag the dock dividers to resize them, and use **View** to reopen a closed dock.

Choose **File → Save Game** or press **Ctrl+S** to save edits to the open game in its database or Clipbase batch. To keep Clipbase edits after exiting Homebase, save Clipbase as a database or export it as PGN. Back up the entire `.ocdb` folder, including its `edits` subfolder. Homebase versions before 0.8.0 read the original game records in folders with saved edits. Export PGN from 0.8.0 or later to exchange the edited games.

In the Board's **Survey** tab, choose **Open Book** to see the moves and weights from a Polyglot book at the current standard-chess position. After moving the board to a different position, select **Use Board Position** to look it up. **Export PGN Survey** saves the book lines from the position shown in the tab.

## Check and compact databases

Select a saved database in **Databases** and use the **Database** menu.

- **Check Database** reads every game, replays its moves and compares the files with the checksums that Homebase stores when it writes a database. **Check Results** lists the problems. A database from a version before 0.18.0 gets checksums at its first check without problems.
- **Copy Readable Games…** saves the games that can still be read from a damaged database to a new one. A damaged database stays in the list, so you can check and copy it even if its games do not open.
- **Compact Database** merges the games you saved from the Board into the main files. Sorting and searching then take as long as before the edits. It needs free space for a second copy of the database. If it is interrupted, the database stays complete.

```powershell
ocdb-cli check games.ocdb
ocdb-cli compact games.ocdb
ocdb-cli copy-readable games.ocdb readable.ocdb
```

`check` and `copy-readable` return 1 when a game has a problem or was left out.

## Unsaved work after a crash

Homebase keeps a copy of Clipbase, the unsaved game on the Board and the unsaved changes in PGN Source while it runs. If it ends before you save them, for example because of a crash, a restart of Windows or an upgrade, the Databases window offers them at the next start. **Restore Work** brings them back, and **Discard Work…** deletes them. Closing Homebase normally deletes the copy.

If a game has changed in its database in the meantime, the unsaved version is added to the end of Clipbase. If a PGN file has changed, the edited games open in PGN Source as a separate file. Changes made in the last second before a crash can be missing, and on a very large game up to the last minute.

## Opening tree

Open the Board's **Opening Tree** tab, or choose **Opening Tree → Show Opening Tree**, to see what was played from the Board's position in the active database or Clipbase. Each move shows its number of games, White's score, and the wins, draws, losses and unfinished games. The tree counts every game in the database, including games hidden by the table filters. It follows the Board as you move.

Double-click a move or select **Play Move** to play it on the Board. **Show Games** lists the games that reached the position in the Database window, where you can filter and sort them further. Opening one of them starts the Board at that position. **Copy Move Statistics** in the menu copies the table as tab-separated text.

The search covers the main line of each game and counts a game once, at its first visit. Games that reach the position by another move order are included. Castling rights, en passant and the side to move must match. Homebase indexes the positions when you first open the tab for a database of 16,384 games or more. It saves the index as `positions.idx` in the `.ocdb` folder, at 64 bytes per game, and reuses it from then on. Saved edits do not require a new index. You can delete the file at any time, and Homebase builds it again when needed. The CLI prints the same statistics for a FEN, and can build the index in advance.

```powershell
ocdb-cli index-positions games.ocdb
ocdb-cli position games.ocdb "rnbqkbnr/pp1ppppp/8/2p5/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2"
```

## Stockfish analysis

On the Board, select **Start Stockfish** in **Analysis**. **Lines** sets how many principal variations Stockfish displays. The lines follow the position and variation on the Board. Both the table and the evaluation bar use White’s perspective. The installer includes Stockfish 19. **Analysis → Choose Stockfish** selects a different local executable.

Set **Depth**, then select **Analyze Game and Save** to analyze the starting position and every move on the main line. Homebase writes the evaluations as PGN `[%eval …]` comments and adds move-quality NAGs for moves that lose at least 0.60, 1.20, or 2.50 pawns against Stockfish’s best move at that depth. Existing comments and manually assigned quality NAGs are preserved. Rerunning analysis replaces previous Homebase evaluations and quality NAGs. Undo treats the analysis as one edit. Cancel discards the pending analysis.

## Syzygy tablebases

Open the Board’s **Syzygy** tab to see each legal move and its result for the side to move. Syzygy supports up to seven pieces with no castling rights. It uses the position’s half-move clock, and shows **Unavailable** for moves that need more files. Double-click a move to play it on the Board.

Open **Analysis → Manage Tablebases…** to choose a folder containing `.rtbw` and `.rtbz` files, refresh the list, or delete selected files. To download for the current position, use **For This Position**, click **Select Missing**, then **Download Selected**. This includes files for material reachable by capture or promotion. Filters for three through seven pieces let you choose specific files and show the download size before you start.

Running a probe uses local files. Downloads come from the Lichess mirror and must match the published sizes and SHA-256 hashes. Cancelling keeps the files already verified. The default folder is in Homebase’s local application data and persists across upgrades. [Lichess Syzygy mirror](https://tablebase.lichess.ovh/tables/standard/)

## Engine tournaments

Open **Window → Engine Tournaments** or press **Ctrl+4**. Add UCI executables and edit their names in the engine table. Set the time per side, increment per move, rounds per pairing, and concurrency. **Start Tournament** runs a round robin, with each pairing playing both colors each round. The installer includes fastchess, and the initial setup uses two instances of the bundled Stockfish.

The Games table shows games as they start and finish. Standings show wins, draws, losses, and points. Each completed PGN imports automatically into Clipbase while the tournament runs. **Stop Tournament** stops the engines and preserves completed games. **Open Run Folder** shows `completed.pgn`, the original fastchess PGN, the event stream, and the process log. Use a Windows-compatible engine path if fastchess cannot launch an executable from its current location.

## PGN Tools

Open **Window → PGN Tools** or press **Ctrl+6** to filter, clean, split and join PGN files with pgn-extract. Homebase looks for `pgn-extract.exe` in its `tools` folder and on `PATH`. Otherwise use **Choose pgn-extract.exe** once. Version 26-05 is tested, and versions without the `--summary` option, such as 25-01, do not work. [pgn-extract](https://www.cs.kent.ac.uk/people/staff/djb/pgn-extract/)

Add PGN files or `.ocdb` databases, set the options, and select **Write Output**. Several inputs are joined in the order of the list. The output is always a new file, or a new folder when you split by number of games or ECO code. **Import Output to Clipbase** opens a single output file in the Database window.

- **Keep games** limits the output by player, event, ECO code, result, years, ratings and length. A game must match every field you fill in. Names match by substring, and capital and small letters must match. Games without a date or a rating do not match limits on them.
- **Move games with repeated moves to a separate file** writes them to `<name>-same-moves.pgn`. pgn-extract compares only the moves, so the file can include short games between different players and games without moves. Check it before you delete it.
- **Set ECO codes from the moves** needs `eco.pgn` in the same folder as `pgn-extract.exe`. It replaces the codes already in the games.

pgn-extract leaves out games it cannot read, for example when a move is illegal. The result shows how many games were left out, and `<name>-report.txt` lists the problems with their line numbers. When you split, both extra files are in the output folder. Cancelling, a failure, or a full disk leaves no output.

## PGN Source

Open **Window → PGN Source** or press **Ctrl+7** to edit a PGN file without importing it. Files of many gigabytes open in seconds, and you can also pass a `.pgn` file to `OpenChessDb.exe`. While a file is open, other programs can read it but not change it.

- **Games** lists the file. Type in **Find games** to show games that contain every word in a tag, and select a column heading to sort. A `*` marks games with unsaved changes.
- **Source** holds the selected game as text. The board follows the caret. Playing a move on the board adds it to the text, as a variation where the game already has another move. Comments, move symbols and tags also edit the text, and **Undo** covers all of them until you open another game.
- If the text cannot be read as a game, the problem is underlined and the board is marked out of date from there on. **F8** goes to the problem.
- **Tag Values** lists every player, event, site, date, round or ECO code with its number of games. Select one, enter a new value and choose **Change Games** to correct it in the whole file. **Edit → Undo Tag Change** reverses this.
- **Tools → Check File** reads every game as the importer does and lists those with problems.

Nothing changes on disk until you save. **Save** writes a complete new file beside the original and then replaces it, so it needs free space for a second copy, and the original stays intact if you cancel or something fails. Text that you did not change keeps its exact bytes. To use Stockfish or Ordo on the games, choose **Tools → Import into Clipbase**. **Open in PGN Tools** adds the file to the pgn-extract window. Both read the saved file.

## Crosstables

Select an event in the **Tournaments** tab and choose **Show Tournament Crosstable**. You can also filter the Games tab and open the **Crosstable** tab, which always uses the games that the Games tab lists, up to 2,000 players.

**Layout** has three choices:

- **By Opponent** gives each player a column with the results against them. More than four games between two players are shown as points out of games.
- **By Round** gives each round a column. `12w½` is a draw with White against player 12, and `*` marks an unfinished game. Without round numbers, each player's games are counted in order.
- **Automatic** uses the first layout when at least 60 percent of the pairs met, and the second otherwise.

Players with equal points are ordered by Sonneborn-Berger when at least 60 percent of the pairs met, and by Buchholz otherwise. Both count only the listed games, so they can differ from the official table when byes or games are missing. Double-click a result to open its game. **Copy Crosstable** copies the table for a spreadsheet, and **Export Crosstable as CSV…** saves it. Each spelling of a name is a separate player.

## Player ratings

Open the **Ratings** tab in the Database window and select **Calculate Ratings** to rate the players with Ordo. It uses the games that the Games tab lists, so filter there first to rate a single event or year. Homebase looks for `ordo.exe` or `ordo-win64.exe` in its `tools` folder and on `PATH`. Otherwise use **Choose Ordo…** once. Versions 1.0 and 1.2.6 are tested. [Ordo](https://github.com/michiguel/Ordo)

- **Average rating** sets the average of all rated players. With a **Fixed player**, that player gets this rating instead and everyone else is placed around it.
- **Minimum games** leaves out players with fewer games. Raise it for large databases. Ratings from a few games are unreliable, and they make the calculation slow.
- **Simulations** estimates the error margins. The ratings appear first and can be used while the simulations run. Simulations can take hours when many players have only a few games.

Ratings can only compare players whose results connect them. Homebase rates the largest group in which every player can be reached from every other through losses and draws. Players who won or lost all their games are outside it. The text below the table states how many players and games were left out.

Double-click a player to list their games. **Export Ratings as CSV…** saves the table in its current order. Ratings count each spelling of a name as a separate player, so normalize player names first if the database mixes spellings.

## Normalize player names

In **Players** or **Tools**, select **Normalize Player Names** and choose where to save the new `.ocdb` database. Homebase automatically uses the bundled Scid spelling list to update matching White and Black tags in the current database or Clipbase. It opens the new copy when the job completes and preserves the original.

For custom corrections, use **Export Name Template** to save the distinct recorded names as UTF-8 tab-separated text. Fill in the name parts for the aliases you want to change. A particle goes before the family name, and the given name and suffix follow it. Leave all four parts blank to keep the recorded spelling. Both lists match aliases exactly.

```tsv
alias	family	given	particle	suffix
King, M.L.	King	Martin Luther		Jr.
```

Select **Tools → Normalize with Custom List** and choose the edited TSV or a packed `.bin`. The CLI can compile a TSV for repeated use.

```powershell
ocdb-cli pack-player-names names.tsv names.bin
ocdb-cli normalize-player-names games.ocdb names.bin normalized.ocdb
```

**Columns** shows or hides fields and remembers your choices. The default columns include players, Elos, result, ply count, ECO, opening, variation, event, site, date, and round. Optional columns include tournament board, Chess960 starting position number, federations, FIDE IDs, teams, time control, and termination. Ply counts come from the PGN tag when present, or from the stored main line. Chess960 positions use the 0–959 numbering when the starting array can be identified.

## Opening books

Open **Window → Opening Books** or press **Ctrl+5**. Open a standard-chess Polyglot `.bin` file to see moves, weights, and learning values. Double-click a move to follow it, or paste a FEN to jump to a position. **Export PGN Survey** follows the book from the displayed position up to the selected depth and records book weights as comments.

For **Make Book from PGN**, choose a compatible Windows Polyglot executable once and Homebase will remember it. The app runs Polyglot's `make-book` command and displays its output. Opening an existing book and exporting a survey are built into Homebase. [Polyglot documentation](https://github.com/ddugovic/polyglot/blob/master/README)

## Windows build

Homebase is a [Titania](../README.md) app. It builds with the shared toolchain in `D:\titania\toolchain` (MSVC 14.52, Qt 6.12.1, CMake, Ninja and vcpkg) and fetches [`titania-ui`](https://github.com/ianrastall/titania-ui) at a pinned tag from GitHub, which supplies the theme, Settings, About, docking, build conventions and installer tooling. CMake also fetches the pinned Qt Advanced Docking System source at first configure.

```powershell
. D:\titania\toolchain\Enter-Toolchain.ps1
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release
.\build\windows-msvc-release\bin\OpenChessDb.exe --show-all-windows
```

Use `windows-msvc-debug` for the Debug build. `build\<preset>\bin` holds the app, the docking DLL, the CLI, the C ABI DLL and the tests. The suite covers the Qt-free core, the C ABI from a C caller, the CLI, the view models, an offscreen desktop smoke test, and the Titania style check.

`.\installer\build.ps1` writes `HomebaseSetup.exe` to the project root after a Release build and keeps a copy in `build\installer`. Setup includes the Qt and MSVC runtimes and license notices. `.\installer\test.ps1` installs it into a temporary folder, checks the Start shortcut and application ID, runs the installed app and CLI without the Qt SDK, and uninstalls; it refuses to run while Homebase is installed. `.\installer\test-upgrade.ps1` upgrades a copy of the installed release under a separate name while its app is open, and checks that unsaved work, settings and data remain. Close Homebase before you run it.

See [architecture](docs/architecture.md), [handoff](HANDOFF.md), and [third-party dependencies](THIRD_PARTY.md). Homebase source is licensed under [GPL-3.0-only](LICENSE).
