# Changelog

All notable changes to this project are documented in this file.

## 0.1.0 - 2026-07-30

### Added

- PipeWire SPA playback sink backed by Android AAudio.
- Native and libhybris API loaders with runtime backend selection at build time.
- DataLoop-owned graph clock, SPSC audio ring, prefill, drain, and xrun telemetry.
- Explicit libhybris CFI opt-in support for Android callback targets.
- Stable 96 kHz stereo F32LE container configuration.
- Fedora 44 aarch64 RPM and standalone aarch64 Nix packaging.
- Reversible RPM/Nix activation script with PipeWire service integration.

### Packaging Scope

- Release binaries use the libhybris backend only.
- Release packages support aarch64; the RPM targets Fedora 44.
- Package builds disable test and diagnostic targets.
