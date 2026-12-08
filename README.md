# PipeWire AAudio Sink

Standalone PipeWire SPA playback backend for Android/Termux and glibc
Linux-on-Android environments. It exports
`api.aaudio.pcm.sink` from `libspa-aaudio.so` and plays through Android AAudio.

PipeWire's DataLoop owns an absolute monotonic timerfd. Each negotiated graph
period updates `SPA_IO_Clock` and requests one graph cycle; the AAudio callback
only consumes a prefilled SPSC ring and never waits for PipeWire.

## Requirements

- Android API 28 or newer
- PipeWire runtime and SPA development headers with `spa_loop_locked()`
  support (e.g. PipeWire 1.6.8)
- Native build: AAudio headers and `libaaudio.so`
- glibc build: API 35 AAudio declarations and Linux-on-droid libhybris
- Clang, Meson, and Ninja
- WirePlumber only when automatic linking is wanted

Stock PipeWire 1.4.9 headers lack `spa_loop_locked()` and cannot build this
plugin. For either backend, `meson setup` checks the headers selected by
`libspa-0.2` and stops if the API is missing. If you use a backport, make sure
the PipeWire runtime supports it too.

## Build And Install

### Native Termux Build

Run natively inside Termux/bionic:

```sh
meson setup build --prefix="$PREFIX" --libdir=lib -Daaudio_backend=native
meson compile -C build
meson test -C build --print-errorlogs
meson install -C build
```

The installed plugin is:

```text
$PREFIX/lib/spa-0.2/aaudio/libspa-aaudio.so
```

### glibc/libhybris Build

The glibc backend opens Android `libaaudio.so` with `hybris_dlopen`; the glibc
loader never links it directly. The device's libhybris Q linker must:

- expose process-local CFI opt-in through `hybris_cfi_enable()`;
- mark glibc hooks and registered callbacks as unchecked CFI targets;
- export `hybris_cfi_add_unchecked()`;
- route allocator symbols from Android DSOs to Android libc;
- build `libhybris-common.so` without an executable-stack requirement.

Source builds require a compatible patched libhybris runtime and development
header. The Fedora/Nix artifacts below bundle the verified aarch64 runtime in a
private library directory, so they do not replace a system libhybris package.

Build and run the silent five-lifecycle probe:

```sh
meson setup build-hybris --prefix=/usr --libdir=lib64 \
  -Daaudio_backend=hybris
meson compile -C build-hybris
meson test -C build-hybris --print-errorlogs
./build-hybris/aaudio-hybris-probe
meson install -C build-hybris
```

The installed glibc plugin is:

```text
/usr/lib64/spa-0.2/aaudio/libspa-aaudio.so
```

For the container's existing PipeWire server, install
`config/container/90-aaudio-direct.conf` as
`~/.config/pipewire/pipewire.conf.d/90-aaudio-direct.conf`. This creates
`aaudio_output` in the same PipeWire graph; no Termux PipeWire, NetJACK2, or
Pulse tunnel is involved.

## Start PipeWire Manually

For Termux-only clients, a normal private runtime is sufficient:

```sh
runtime="$PREFIX/tmp/pw-aaudio-runtime"
mkdir -p "$runtime"
chmod 700 "$runtime"
XDG_RUNTIME_DIR="$runtime" \
PIPEWIRE_RUNTIME_DIR="$runtime" \
PIPEWIRE_DEBUG=3 \
pipewire
```

Start WirePlumber in another Termux shell when clients should autoconnect:

```sh
runtime="$PREFIX/tmp/pw-aaudio-runtime"
XDG_RUNTIME_DIR="$runtime" \
PIPEWIRE_RUNTIME_DIR="$runtime" \
PIPEWIRE_REMOTE=pipewire-0 \
wireplumber
```

### Linux qpwgraph Access

Termux's `$PREFIX/tmp` is visible as `/tmp` in the companion Linux environment.
To let Linux clients cross the Android PID namespace, add this PipeWire config
override for the test server:

```sh
config_root="$PREFIX/tmp/pw-aaudio-config"
mkdir -p "$config_root/pipewire/pipewire.conf.d"
cat > "$config_root/pipewire/pipewire.conf.d/99-aaudio-shared.conf" <<'EOF'
module.access.args = {
    access.socket = { pipewire-0 = "unrestricted" }
}
EOF
```

`unrestricted` disables PipeWire client permission checks on that socket. Use it
only for an isolated local test runtime.

Start PipeWire with `XDG_CONFIG_HOME="$config_root"` in addition to the runtime
variables shown above.

Launch qpwgraph on Linux:

```sh
DISPLAY=:0 \
XDG_RUNTIME_DIR=/tmp/pw-aaudio-runtime \
PIPEWIRE_RUNTIME_DIR=/tmp/pw-aaudio-runtime \
PIPEWIRE_REMOTE=pipewire-0 \
qpwgraph
```

## Create The Sink

```sh
runtime="$PREFIX/tmp/pw-aaudio-runtime"
XDG_RUNTIME_DIR="$runtime" \
PIPEWIRE_RUNTIME_DIR="$runtime" \
PIPEWIRE_REMOTE=pipewire-0 \
pw-cli create-node adapter '{
  factory.name = api.aaudio.pcm.sink
  library.name = aaudio/libspa-aaudio
  node.name = aaudio_output
  node.description = "AAudio Output"
  media.class = Audio/Sink
  object.linger = true
  node.driver = true
  priority.driver = 250000
  audio.format = F32LE
  audio.rate = 96000
  audio.channels = 2
  audio.position = [ FL FR ]
}'
```

`pw-cli create-node` prints nothing on success. Inspect the node with:

```sh
pw-cli list-objects Node
```

Destroy it by ID:

```sh
pw-cli destroy "$NODE_ID"
```

## Properties

| Property | Default | Values |
| --- | --- | --- |
| `audio.format` | `S16LE` | `S16LE`, `F32LE` |
| `audio.rate` | `48000` | Positive integer |
| `audio.channels` | `2` | `1..SPA_AUDIO_MAX_CHANNELS` |
| `audio.position` | `[ FL FR ]` | SPA channel-position array |
| `aaudio.performance-mode` | `low-latency` | `none`, `power-saving`, `low-latency` |
| `aaudio.sharing-mode` | `shared` | `shared`, `exclusive` |
| `aaudio.buffer-capacity` | `0` | Frames; zero lets AAudio choose |
| `aaudio.frames-per-callback` | `0` | Frames; zero lets AAudio choose |
| `aaudio.session-id` | `allocate` | `none`, `allocate`, positive ID |
| `aaudio.latency-ms` | unset | Non-negative reporting override |
| `aaudio.no-close-hack` | `false` | Boolean |

`aaudio.no-close-hack=true` stops but intentionally does not close the AAudio
object on suspend/unload. It is only for devices where `AAudioStream_close()` is
known to crash; the object remains retained until the PipeWire process exits.

## Buffering And Timing

- AAudio callback lengths depend on the device and may vary within one stream.
- PipeWire graph duration comes from `SPA_IO_Position.clock.target_duration`; the
  tested graph uses 1024 frames.
- PipeWire's DataLoop timerfd advances the graph at the negotiated target
  duration and rate, independently of AAudio callback size and ring fill.
- Startup outputs silence until the ring holds the largest callback seen so far
  (at least the reported callback or burst size) plus two graph periods. If
  rates differ, the sink uses the incoming PCM block size for the margin.
- Ring allocation is independent of that threshold. It accounts for AAudio
  buffer sizes and `clock.quantum-limit`, leaving room for a whole SPA block
  to cross the threshold without a partial write.
- Pause drains the ring, requests AAudio stop, waits for `STOPPED`, and only
  then closes the stream.

## Verification

Deterministic tests:

```sh
meson test -C build --print-errorlogs
```

glibc loader/callback probe:

```sh
./build-hybris/aaudio-hybris-probe
```

On the tested direct glibc path, verification uses a 70-second 96 kHz/F32 stream
and five complete application lifecycles. The timer, ring, AAudio, and PipeWire
graph counters must remain clean throughout steady playback.

Real-device short-sound test:

```sh
PW_AAUDIO_NODE=aaudio_test \
  "$PREFIX/share/spa-aaudio/aaudio-smoke-test.sh"
```

Continuous playback test:

```sh
PW_AAUDIO_NODE=aaudio_flac \
PW_AAUDIO_PLAYS=1 \
PW_AAUDIO_PLAY_SECONDS=60 \
PW_AAUDIO_SAMPLE="/storage/emulated/0/Download/netease/cloudmusic/Music/Zen it - Angel.flac" \
  "$PREFIX/share/spa-aaudio/aaudio-smoke-test.sh"
```

The smoke test requires:

- `timer_cycles` is positive
- `timer_skipped=0`
- `timer_invalid=0`
- `timer_ready_errors=0`
- `underruns=0`
- AAudio xrun count remains zero
- `ring_start_fill` reaches the nonzero `ring_target` before playback
- complete ring drain and no drain timeout
- no PipeWire `client missed`, graph xrun, or client `ERR` growth

## AArch64 Packages

The packaged build supports Fedora 44 on aarch64 and the libhybris backend
only. It compiles this SPA plugin from source, disables all test and diagnostic
targets, and bundles the required patched `libhybris-common` and Android Q
linker as a checksum-pinned private runtime. The default installed PipeWire
profile is 48 kHz stereo F32LE.

Build the Fedora RPM:

```sh
./packaging/build-rpm.sh
```

Build the standalone Nix derivation:

```sh
nix-build default.nix --no-out-link
```

Activate either package with the unified installer:

```sh
./install.sh rpm dist/aarch64/pw-aaudio-sink-hybris-0.1.0-1.fc44.aarch64.rpm
./install.sh nix ./default.nix
```

The installer backs up an existing PipeWire configuration and service drop-in,
then restarts PipeWire, WirePlumber, and pipewire-pulse. Restore the original
user configuration without removing the RPM or Nix store object with:

```sh
./install.sh uninstall
```

Generated deliverables and their SHA-256 manifest are placed in
`dist/aarch64/`. Releases that include the prebuilt libhybris payload also ship
the complete corresponding source archive documented in
`packaging/libhybris/README.md`.

## License

LGPL-2.1-or-later.
