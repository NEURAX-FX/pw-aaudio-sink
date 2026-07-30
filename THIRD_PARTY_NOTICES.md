# Third-Party Notices

This repository includes the following third-party material needed for
reproducible aarch64 package builds.

## libhybris runtime

`packaging/prebuilt/aarch64/` contains a patched `libhybris-common` runtime,
Android Q linker, and the public `hybris/common/dlfcn.h` header. The accompanying
upstream license texts are stored under
`packaging/prebuilt/aarch64/licenses/`.

The payload is checksum-pinned by
`packaging/prebuilt/aarch64/SHA256SUMS`. It is bundled privately by the RPM and
Nix packages and is not installed as a replacement for a distribution
libhybris package.

The exact corresponding source is pinned and documented under
`packaging/libhybris/`. GitHub Releases that distribute the binary payload also
include `libhybris-a1b03ce-pw-aaudio.tar.xz`, containing the upstream source at
commit `a1b03ce5d01f03e783eaf42bae144ec38f49f1f6` with the published patch
applied.

## PipeWire SPA headers

`packaging/build-deps/spa-1.6.8/` contains the PipeWire 1.6.8 SPA header snapshot
and pkg-config metadata used by the standalone Nix build. PipeWire is licensed
under the MIT license; its license text is included as
`packaging/build-deps/spa-1.6.8/LICENSE`.

## Android AAudio declarations

`compat/aaudio/AAudio.h` is a compatibility snapshot of Android's public AAudio
API declarations and retains its upstream Apache-2.0 notice.
