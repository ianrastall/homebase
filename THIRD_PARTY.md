# Third-party dependencies

| Dependency | Phase 1 use | License and upstream |
| --- | --- | --- |
| Qt 6.12.x | Core, Gui, Widgets, Svg | LGPL-3.0 or GPL terms. [Qt open-source licensing](https://www.qt.io/licensing/open-source-lgpl-obligations) |
| Qt Advanced Docking System 4.5.0 | Shared docking library, pinned at `87cffe5d40307c61141c88b88c10c5e7d181d880` | LGPL-2.1. [Source](https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System/tree/87cffe5d40307c61141c88b88c10c5e7d181d880) |
| Catch2 v3 | Development tests through the vcpkg manifest | BSL-1.0. [Source](https://github.com/catchorg/Catch2) |
| vcpkg | Build-time manifest and dependency resolution | MIT. [Pinned baseline](https://github.com/microsoft/vcpkg/tree/9eec002df1cd109f8f104cd966a763daf9751489) |
| Disservin chess-library | SAN parsing, Chess960 and legal move replay, pinned at `e6ef6b7a54a38534864f4cdafe8354162cd3e23e` | MIT. [Source](https://github.com/Disservin/chess-library/tree/e6ef6b7a54a38534864f4cdafe8354162cd3e23e) |

The Windows installer packages Qt Core, Gui, Widgets and Svg from the selected Qt 6.12 kit as separate DLLs. The versioned Qt sources are available from the [Qt release archive](https://download.qt.io/archive/qt/6.12/). It also includes the x64 Microsoft Visual C++ runtime from the selected toolset's redistributable folder.

The Opening Books window can run a separately supplied Polyglot executable to create books. [Polyglot source and documentation](https://github.com/ddugovic/polyglot).

The build patches ADS 4.5.0's Windows version resource generator to read metadata from the ADS checkout. The patch lives in `titania-ui/cmake/FixAdsVersioning.cmake`.

`titania-ui` (The Unlicense) supplies the theme, Settings, About, docking styles, build conventions and installer tooling, pinned by tag in `CMakeLists.txt`.
