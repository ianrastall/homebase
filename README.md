# Homebase · Open Chess Database

Homebase is a free, open-source desktop workspace for chess databases, game analysis, engine tournaments, and opening books. It opens the Databases window. Use **Window** or **Ctrl+1** through **Ctrl+5** to switch windows. Use **View** to reopen closed panels, or `--show-all-windows` to open the full workspace at startup.

## Install and import

Run `HomebaseSetup.exe` on 64-bit Windows 10 (version 1809 or later) or Windows 11. Setup installs for the current user and creates a **Homebase** Start-menu shortcut. Open that shortcut to launch the app. To keep it on the taskbar, right-click the running Homebase icon and choose **Pin to taskbar**.

In **Databases**, choose **File → Import PGN** and select a file. The Jobs panel displays the number of games processed, bytes read, and import rate. Each successful import adds games to the session **Clipbase**. You can browse the games there, then choose **File → Save Clipbase as Database** for an `.ocdb` copy or **Export Clipbase as PGN**. Clipbase itself is temporary and closes with Homebase. **Import PGN with Encoding** lets you select a specific encoding when needed.

The CLI can import directly into a named database and reopen it for PGN export.

```powershell
& "$env:LOCALAPPDATA\Programs\Homebase\ocdb-cli.exe" import games.pgn MyGames.ocdb
& "$env:LOCALAPPDATA\Programs\Homebase\ocdb-cli.exe" export MyGames.ocdb roundtrip.pgn
```

Use `--latin1` for ISO-8859-1 PGNs or `--mixed-encoding` for archives that combine UTF-8 and Windows-1252. Mixed mode interprets bytes outside valid UTF-8 sequences as Windows-1252. The import command accepts `-` as its source for an external binary-safe pipeline. This first import creates a new database. It reports malformed games and leaves the destination unpublished when an import fails. The database format is provisional.

## Opening books

Open **Window → Opening Books** or press **Ctrl+5**. Open a standard-chess Polyglot `.bin` file to see moves, weights, and learning values. Double-click a move to follow it, or paste a FEN to jump to a position. **Export PGN Survey** follows the book from the displayed position up to the selected depth and records book weights as comments.

For **Make Book from PGN**, choose a compatible Windows Polyglot executable once and Homebase will remember it. The app runs Polyglot's `make-book` command and displays its output. Opening an existing book and exporting a survey are built into Homebase. [Polyglot documentation](https://github.com/ddugovic/polyglot/blob/master/README)

## Windows build

Use x64 MSVC Build Tools 14.52, Qt 6.12.x for MSVC with Core, Gui, Widgets and Svg, Kitware's Windows build of CMake 3.28 or later, Ninja, Git, and a bootstrapped vcpkg checkout. The dependency manifest pins the vcpkg baseline at the `2026.10.16` tag. Fetch the tag when preparing vcpkg so the baseline is available locally. CMake fetches the pinned Qt Advanced Docking System source at first configure.

Start in the x64 developer environment with `vcvars64.bat -vcvars_ver=14.52`. In PowerShell, point the build at the installations on your machine.

```powershell
$env:VCPKG_ROOT = 'C:\path\to\vcpkg'
$env:Qt6_ROOT = 'C:\Qt\6.12.1\msvc2022_64'
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release
```

Use `windows-msvc-debug` for the Debug build. An ignored `CMakeUserPresets.json` can define a local preset that inherits the shipped configure preset and sets `Qt6_ROOT`.

```powershell
$env:Path = "$env:Qt6_ROOT\bin;$env:Path"
.\build\windows-msvc-release\app\OpenChessDb.exe --show-all-windows
.\build\windows-msvc-release\cli\ocdb-cli.exe --version
```

To populate the Release app folder with its Qt runtime, run `windeployqt --release --no-translations` on `OpenChessDb.exe`. CMake places the docking DLL beside the executable. The test suite includes an offscreen desktop smoke test and headless C++ core, C ABI, CLI, and view-model tests.

For a setup executable, install Inno Setup 6 and run `./installer/build.ps1` after building Release in the same developer environment. It uses `Qt6_ROOT` and `VCToolsRedistDir` and writes `build/installer/HomebaseSetup.exe`.

See [architecture](docs/architecture.md), [handoff](HANDOFF.md), and [third-party dependencies](THIRD_PARTY.md). Homebase source is licensed under [GPL-3.0-only](LICENSE).
