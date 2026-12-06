# Homebase · Open Chess Database

Homebase is a free, open-source desktop workspace for chess databases, game analysis, engine tournaments, and opening books. It opens the Databases window. Use **Window** or **Ctrl+1** through **Ctrl+5** to switch windows. Use **View** to reopen closed panels, or `--show-all-windows` to open the full workspace at startup.

## Install and import

Run `HomebaseSetup.exe` on 64-bit Windows 10 (version 1809 or later) or Windows 11. Setup installs for the current user, in `D:\Homebase` when drive D exists and otherwise in `%LOCALAPPDATA%\Programs\Homebase`, and creates a **Homebase** Start-menu shortcut. Upgrades keep the existing folder and your settings. Open that shortcut to launch the app. To keep it on the taskbar, right-click the running Homebase icon and choose **Pin to taskbar**.

In **Databases**, choose **File → Import PGN** and select a file. The Jobs panel displays the number of games processed, bytes read, and import rate. Each successful import adds games to the session **Clipbase**. You can browse the games there, then choose **File → Save Clipbase as Database** for an `.ocdb` copy or **Export Clipbase as PGN**. Clipbase itself is temporary and closes with Homebase. **Import PGN with Encoding** lets you select a specific encoding when needed.

The CLI can import directly into a named database and reopen it for PGN export.

```powershell
& "D:\Homebase\ocdb-cli.exe" import games.pgn MyGames.ocdb
& "D:\Homebase\ocdb-cli.exe" export MyGames.ocdb roundtrip.pgn
```

Use `--latin1` for ISO-8859-1 PGNs or `--mixed-encoding` for archives that combine UTF-8 and Windows-1252. Mixed mode interprets bytes outside valid UTF-8 sequences as Windows-1252. The import command accepts `-` as its source for an external binary-safe pipeline. This first import creates a new database. It reports malformed games and leaves the destination unpublished when an import fails. The database format is provisional.

## Browse and sort games

Use **File → Open Database** and select the existing `.ocdb` folder. Use **File → Show Clipbase** to return to the session's imported games.

In the **Games** pane, enter a player name, an event name, or a four-digit year and select **Apply filters**. A player can match either color. Names match by substring without regard to case, and a game must match every field you fill in. Select **Clear filters** to see all games again.

Click a column header to sort every game in the current results. Click it again to reverse the order. Elo, ply counts, and round numbers sort numerically, and empty values stay at the bottom. Filters and sorts run in the background and can be cancelled. Use the page number to jump within the results.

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

`.\installer\build.ps1` writes `build\installer\HomebaseSetup.exe` after a Release build, with the Qt and MSVC runtimes and license notices. `.\installer\test.ps1` installs it into a temporary folder, checks the Start shortcut and application ID, runs the installed app and CLI without the Qt SDK, and uninstalls; it refuses to run while Homebase is installed.

See [architecture](docs/architecture.md), [handoff](HANDOFF.md), and [third-party dependencies](THIRD_PARTY.md). Homebase source is licensed under [GPL-3.0-only](LICENSE).
