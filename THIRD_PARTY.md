# Third-party dependencies

| Dependency | Phase 1 use | License and upstream |
| --- | --- | --- |
| Qt 6.12.x | Core, Gui, Widgets, Svg | LGPL-3.0 or GPL terms. [Qt open-source licensing](https://www.qt.io/licensing/open-source-lgpl-obligations) |
| Qt Advanced Docking System 4.5.0 | Shared docking library, pinned at `87cffe5d40307c61141c88b88c10c5e7d181d880` | LGPL-2.1. [Source](https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System/tree/87cffe5d40307c61141c88b88c10c5e7d181d880) |
| Catch2 v3 | Development tests through the vcpkg manifest | BSL-1.0. [Source](https://github.com/catchorg/Catch2) |
| vcpkg | Build-time manifest and dependency resolution | MIT. [Pinned baseline](https://github.com/microsoft/vcpkg/tree/9eec002df1cd109f8f104cd966a763daf9751489) |

The build patches ADS 4.5.0's Windows version resource generator to read metadata from the ADS checkout. The patch lives in `app/cmake/FixAdsVersioning.cmake`.
