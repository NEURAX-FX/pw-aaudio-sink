{ pkgs ? import (builtins.fetchTarball {
    url = "https://releases.nixos.org/nixpkgs/nixpkgs-26.11pre1043539.9bc02893134c/nixexprs.tar.xz";
    sha256 = "sha256-PlAXr9kpfXhMFU0OQ7qtE8FhLQo21WXFVGqIC85UFyc=";
  }) { } }:

let
  lib = pkgs.lib;
  runtimeLibraries = [ pkgs.stdenv.cc.cc.lib pkgs.glibc ];
  runtimeLibraryPath = lib.makeLibraryPath runtimeLibraries;
  sourceArchivePath = "${toString ./.}/pw-aaudio-sink-hybris-0.1.0.tar.gz";
  sourceTree = lib.cleanSourceWith {
    src = ./.;
    filter = path: type:
      let
        name = baseNameOf path;
      in
      !(lib.elem name [
        ".git"
        ".lcm"
        ".superpowers"
        ".worktrees"
        "Pulse"
        "dist"
        "result"
        "superpowers"
      ]);
  };
  source = if builtins.pathExists sourceArchivePath then
    builtins.path {
      path = sourceArchivePath;
      name = "pw-aaudio-sink-hybris-0.1.0.tar.gz";
    }
  else
    sourceTree;
in
assert pkgs.stdenv.hostPlatform.system == "aarch64-linux";
pkgs.stdenv.mkDerivation {
  pname = "pw-aaudio-sink-hybris";
  version = "0.1.0";
  src = source;

  nativeBuildInputs = [
    pkgs.meson
    pkgs.ninja
    pkgs.patchelf
    pkgs.pkg-config
  ];

  buildInputs = [ pkgs.stdenv.cc.cc.lib ];

  mesonFlags = [
    "-Daaudio_backend=hybris"
    "-Dbuild_tests=false"
  ];

  doCheck = false;
  dontPatchELF = true;
  dontStrip = true;

  preConfigure = ''
    (cd packaging/prebuilt/aarch64 && sha256sum -c SHA256SUMS)
    ln -s libhybris-common.so.1.0.0 \
      packaging/prebuilt/aarch64/lib/libhybris-common.so
    export NIX_CFLAGS_COMPILE="$NIX_CFLAGS_COMPILE \
      -I$PWD/packaging/prebuilt/aarch64/include"
    export NIX_LDFLAGS="$NIX_LDFLAGS \
      -L$PWD/packaging/prebuilt/aarch64/lib"
    export PKG_CONFIG_PATH="$PWD/packaging/build-deps/spa-1.6.8/lib/pkgconfig"
  '';

  postInstall = ''
    private="$out/lib/pw-aaudio-sink-hybris"
    mkdir -p "$private/libhybris/linker" \
      "$out/share/pw-aaudio-sink-hybris" \
      "$out/share/licenses/pw-aaudio-sink-hybris"

    cp -p ../packaging/prebuilt/aarch64/lib/libhybris-common.so.1.0.0 \
      "$private/libhybris-common.so.1.0.0"
    ln -s libhybris-common.so.1.0.0 "$private/libhybris-common.so.1"
    ln -s libhybris-common.so.1.0.0 "$private/libhybris-common.so"
    cp -p ../packaging/prebuilt/aarch64/lib/libhybris/linker/q.so \
      "$private/libhybris/linker/q.so"

    cp ../config/container/90-aaudio-direct.conf \
      "$out/share/pw-aaudio-sink-hybris/90-aaudio-direct.conf"
    cp ../packaging/prebuilt/aarch64/licenses/LICENSE.* \
      "$out/share/licenses/pw-aaudio-sink-hybris/"
    cp ../packaging/build-deps/spa-1.6.8/LICENSE \
      "$out/share/licenses/pw-aaudio-sink-hybris/LICENSE.PipeWire"

    patchelf --set-rpath \
      "\$ORIGIN/../../pw-aaudio-sink-hybris:${runtimeLibraryPath}" \
      "$out/lib/spa-0.2/aaudio/libspa-aaudio.so"
    patchelf --set-rpath "${runtimeLibraryPath}" \
      "$private/libhybris-common.so.1.0.0"
  '';

  meta = {
    description = "PipeWire AAudio sink with a private prebuilt libhybris runtime";
    license = with lib.licenses; [ lgpl21Plus asl20 bsd2 bsd3 isc mit ];
    platforms = [ "aarch64-linux" ];
  };
}
