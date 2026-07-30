#!/usr/bin/env bash
set -euo pipefail

readonly name=pw-aaudio-sink-hybris
readonly version=0.1.0
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)

if [[ $(uname -m) != aarch64 ]]; then
    printf 'error: RPM build requires aarch64\n' >&2
    exit 1
fi

install -d -m 0755 "$root/dist/aarch64"
topdir=$(mktemp -d /tmp/opencode/pw-aaudio-rpmbuild.XXXXXX)
trap 'rm -rf "$topdir"' EXIT
mkdir -p "$topdir"/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}

archive="$topdir/SOURCES/$name-$version.tar.gz"
tar --sort=name \
    --mtime='UTC 2026-07-30' \
    --owner=0 --group=0 --numeric-owner \
    --exclude='./.git' \
    --exclude='./.lcm' \
    --exclude='./.superpowers' \
    --exclude='./.worktrees' \
    --exclude='./Pulse' \
    --exclude='./docs/superpowers' \
    --exclude='./dist' \
    --exclude='./result' \
    --exclude='./build' \
    --exclude='./build-*' \
    --transform="s#^\.#$name-$version#" \
    -C "$root" -czf "$archive" .

cp "$root/packaging/rpm/pw-aaudio-sink-hybris.spec" "$topdir/SPECS/"
rpmbuild -bb \
    --define "_topdir $topdir" \
    "$topdir/SPECS/pw-aaudio-sink-hybris.spec"

rpm_path="$topdir/RPMS/aarch64/$name-$version-1.fc44.aarch64.rpm"
if [[ ! -f $rpm_path ]]; then
    printf 'error: expected RPM was not produced: %s\n' "$rpm_path" >&2
    exit 1
fi

cp "$rpm_path" "$root/dist/aarch64/"
cp "$archive" "$root/dist/aarch64/"
printf '%s\n' "$root/dist/aarch64/$(basename "$rpm_path")"
