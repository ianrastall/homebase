# Homebase

- Homebase is a Titania app. Follow `D:\titania\AGENTS.md` and the standards in `D:\titania\design-specs`. Build inside `D:\titania\toolchain\Enter-Toolchain.ps1`.
- Keep work aligned with the active phase in `docs/architecture.md` and `HANDOFF.md`.
- Use C++23. Keep Qt out of `chesscore`, `chesscore_c`, `cli`, and core tests. Widgets consume view models. View models link Qt Core and Gui only. Services own child process and download integrations.
- Keep the public C header usable by a C compiler. The external ABI uses fixed-width status values, UTF-8, caller-owned buffers, and explicit versioning.
- Put generated output in `build/` and keep machine settings in the ignored `CMakeUserPresets.json` or environment variables.
- Verify changes through the shipped configure, build, and test presets when the matching tools are available.
