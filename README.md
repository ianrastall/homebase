# Homebase · Open Chess Database

Homebase is a free, open-source desktop workspace for chess databases, game analysis, and engine tournaments. The Phase 1 app opens the Databases window. Use **Window** or **Ctrl+1** through **Ctrl+4** to open or focus the four workspace windows. Use **View** to reopen closed panels, or `--show-all-windows` to open the full workspace at startup.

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

See [architecture](docs/architecture.md), [handoff](HANDOFF.md), and [third-party dependencies](THIRD_PARTY.md). Homebase source is licensed under [GPL-3.0-only](LICENSE).
