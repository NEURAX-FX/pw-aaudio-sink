#!/usr/bin/env bash
set -euo pipefail

readonly upstream=https://github.com/Linux-on-droid/libhybris.git
readonly base=a1b03ce5d01f03e783eaf42bae144ec38f49f1f6
readonly archive_name=libhybris-a1b03ce-pw-aaudio
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
output_dir=${1:-$root/dist/aarch64}
patch_file=$root/packaging/libhybris/libhybris-a1b03ce-pw-aaudio.patch

install -d -m 0755 "$output_dir"
temporary=$(mktemp -d /tmp/libhybris-source.XXXXXX)
trap 'rm -rf "$temporary"' EXIT

if [[ -n ${LIBHYBRIS_REPO:-} ]]; then
    repository=$(realpath -e "$LIBHYBRIS_REPO")
else
    repository=$temporary/repository
    git clone --quiet --filter=blob:none --no-checkout "$upstream" "$repository"
fi

git -C "$repository" cat-file -e "$base^{commit}"
git -C "$repository" archive --format=tar --prefix="$archive_name/" "$base" |
    tar -xf - -C "$temporary"
patch --batch --forward -d "$temporary/$archive_name" -p1 < "$patch_file"

tar --sort=name \
    --mtime='UTC 2026-07-30' \
    --owner=0 --group=0 --numeric-owner \
    -C "$temporary" -cJf "$output_dir/$archive_name.tar.xz" "$archive_name"

printf '%s\n' "$output_dir/$archive_name.tar.xz"
