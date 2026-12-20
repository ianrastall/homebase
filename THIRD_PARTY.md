# Third-party dependencies

| Dependency | Phase 1 use | License and upstream |
| --- | --- | --- |
| Qt 6.12.x | Core, Gui, Widgets, Svg, Network | LGPL-3.0 or GPL terms. [Qt open-source licensing](https://www.qt.io/licensing/open-source-lgpl-obligations) |
| Qt Advanced Docking System 4.5.0 | Shared docking library, pinned at `87cffe5d40307c61141c88b88c10c5e7d181d880` | LGPL-2.1. [Source](https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System/tree/87cffe5d40307c61141c88b88c10c5e7d181d880) |
| Catch2 v3 | Development tests through the vcpkg manifest | BSL-1.0. [Source](https://github.com/catchorg/Catch2) |
| vcpkg | Build-time manifest and dependency resolution | MIT. [Pinned baseline](https://github.com/microsoft/vcpkg/tree/9eec002df1cd109f8f104cd966a763daf9751489) |
| Disservin chess-library | SAN parsing, Chess960 and legal move replay, pinned at `e6ef6b7a54a38534864f4cdafe8354162cd3e23e` | MIT. [Source](https://github.com/Disservin/chess-library/tree/e6ef6b7a54a38534864f4cdafe8354162cd3e23e) |
| Merida by Armando Hernandez Marroquin | Board and preview artwork, with the original SVG files from Lichess | GPL-2.0-or-later. [Source](https://github.com/lichess-org/lila/tree/9e780e9f2ce4b18a1c7991b9fe0b069c001459b8/public/piece/merida) · [License notice](https://github.com/lichess-org/lila/blob/9e780e9f2ce4b18a1c7991b9fe0b069c001459b8/COPYING.md) |
| Scid Player Data (April 2021) | Bundled player spelling corrections | GPL-2.0-or-later. Copyright 2001–2015 Franz Nagl and Heinz van Saanen, and 2018–2021 Uwe Klimmek. [Upstream distribution](https://sourceforge.net/projects/scid/files/Player%20Data/) · [Source archive](https://deb.debian.org/debian/pool/main/s/scid-spell-data/scid-spell-data_202104.orig.tar.gz) |
| Stockfish 19 | Board analysis via UCI in a separate process | GPL-3.0. [Official release and source](https://github.com/official-stockfish/Stockfish/releases/tag/sf_19) · [NNUE network](https://tests.stockfishchess.org/api/nn/nn-1a298aa575a0.nnue) |
| fastchess 1.8.3-alpha | Round-robin UCI engine tournaments in a separate process | MIT and bundled dependency notices. [Official release and source](https://github.com/Disservin/fastchess/releases/tag/v1.8.3-alpha) |
| Fathom | Offline Syzygy tablebase probing | MIT. [Pinned source](https://github.com/jdart1/Fathom/tree/c9c6fef0dddc05d2e242c183acf5833149ab676d) |

Homebase adapts `spellings0421.ssp` from Scid Player Data. `data/build_player_names.py` extracts player aliases, adds unambiguous spelling forms, and writes the editable TSV in `data/player-names.tar.gz`. The build packs that TSV into `player-names.bin` with `ocdb-cli`. The installer includes the editable archive, generator, and GPL v2 license in `licenses`.

The Windows installer ships the unmodified official Stockfish 19 x64 universal build as `stockfish.exe`. It also includes `Stockfish-GPL-3.0.txt` and `Stockfish-19-source.zip` with the corresponding source, build scripts, and the NNUE network in `licenses`.

The Windows installer ships the official fastchess x64 executable alongside its MIT notice and the original distribution archive with source and dependency licenses in `licenses`.

Homebase vendors the Fathom probe in `core/third_party/fathom`. The local patch uses UTF-8 paths via `CreateFileW` and returns a failed probe when a file cannot be mapped. The installer supplies `Fathom-MIT.txt`. The built-in tablebase catalog pairs the published standard `.rtbw` and `.rtbz` sizes and hashes. Lichess hosts the data files, which Homebase downloads on request. [Sizes](https://tablebase.lichess.ovh/tables/standard/bytes.tsv) · [SHA-256](https://tablebase.lichess.ovh/tables/standard/sha256)

The Windows installer packages Qt Core, Gui, Widgets, Svg, and Network from the selected Qt 6.12 kit as separate DLLs, with the Schannel TLS backend. The versioned Qt sources are available from the [Qt release archive](https://download.qt.io/archive/qt/6.12/). It also includes the x64 Microsoft Visual C++ runtime from the selected toolset's redistributable folder.

The Opening Books window can run a separately supplied Polyglot executable to create books. [Polyglot source and documentation](https://github.com/ddugovic/polyglot).

The PGN Tools window runs a separately supplied pgn-extract executable by David J. Barnes, under GPL-3.0-or-later. The installer does not include it. [pgn-extract source and documentation](https://www.cs.kent.ac.uk/people/staff/djb/pgn-extract/).

The Ratings tab runs a separately supplied Ordo executable by Miguel A. Ballicora, under GPL-3.0-or-later. The installer does not include it. [Ordo source and documentation](https://github.com/michiguel/Ordo).

The build patches ADS 4.5.0's Windows version resource generator to read metadata from the ADS checkout. The patch lives in `titania-ui/cmake/FixAdsVersioning.cmake`.

`titania-ui` (The Unlicense) supplies the theme, Settings, About, docking styles, build conventions and installer tooling, pinned by tag in `CMakeLists.txt`.
