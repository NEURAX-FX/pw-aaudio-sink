# Bundled libhybris Source

The aarch64 release payload contains modified libhybris binaries. Their
corresponding source is defined by:

- Upstream: <https://github.com/Linux-on-droid/libhybris>
- Base commit: `a1b03ce5d01f03e783eaf42bae144ec38f49f1f6`
- Patch: `libhybris-a1b03ce-pw-aaudio.patch`

The patch contains the CFI opt-in, host callback registration, allocator symbol
routing, and non-executable-stack compatibility work used to produce the
bundled `libhybris-common.so.1.0.0` and Android Q linker. It excludes unrelated
Vulkan and generated-file changes from the development checkout.

Create the complete corresponding-source archive with:

```sh
./packaging/libhybris/build-source-archive.sh
```

The script clones the pinned upstream commit when needed. To use an existing
checkout instead:

```sh
LIBHYBRIS_REPO=/path/to/libhybris \
  ./packaging/libhybris/build-source-archive.sh
```

The resulting `libhybris-a1b03ce-pw-aaudio.tar.xz` is included in each GitHub
Release that distributes the prebuilt runtime.
