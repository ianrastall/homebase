# Handoff

## Phase 1

The Windows scaffold provides a shared dark Qt Widgets workspace, four independently dockable top-level shells, and navigation from each window. The `Databases` window opens first. The CLI and C ABI expose the same release version as the app. The C ABI also exposes its independent ABI version.

The Phase 1 test suite exercises the Qt-free core and CLI, the ABI from an actual C caller, view-model navigation under `QCoreApplication`, and the desktop navigation and window lifecycle with the Qt offscreen platform.

## Verification on December 4, 2026

- The Debug and Release presets configured and built with Kitware CMake 4.4.3, MSVC 19.52.37029 in `/std:c++23` mode, and Qt 6.12.1. Each passed all five CTest entries, including closing and reopening dock panels from the desktop menus.
- The separate headless Release build passed its three tests with the desktop targets disabled. On this workstation vcpkg built Catch2 with the installed MSVC 14.44 toolset. The project and test executables were built with MSVC 14.52.
- The local Release application was deployed with `windeployqt` and passed its native Windows smoke test with the Qt kit removed from `PATH`.
- `build/Enter-Phase1Build.ps1` activates the isolated toolchain used for these checks on this workstation. The standard setup is documented in `README.md`.

## Phase 2

Start with the game tree and preserve Chess960 plus custom starting positions in both encoding and PGN round-trips. Add streaming import and per-game binary bodies, then compare size, import throughput, and replay costs on a large corpus before freezing the native format. Record corpus and hardware details alongside the measurements. The `ocdb-cli bench --corpus` workload belongs with those implementations.
