#!/bin/bash
# package.sh - write the tarballs of a release to dist/
#
#   ./package.sh [<tag or commit>]             source tarball (default: HEAD)
#   ./package.sh --binary [<tag or commit>]    source and binary tarball
#
# dist/wineasio-<version>.tar.gz is "git archive" of that commit, so it holds
# exactly the tracked files under wineasio-<version>/. <version> is the tag
# without its "v", or the "git describe" name of a commit between two tags.
#
# dist/wineasio-<version>-x86_64.tar.xz holds the driver for Wine 10.2 and later
# (64-bit and 32-bit hosts), the settings panel and install.sh. It is built from
# the same "git archive", never from the working tree. It is not tied
# to the Wine it was built with (tested with 11.0 and 11.23): the PE files find the
# Unix call dispatcher in ntdll at run time, and the Unix libraries link only
# against libc. The oldest usable glibc is that of
# the system this runs on; .github/workflows/release.yml uses Ubuntu 22.04.
# Needs what the README names for building; WINE_PREFIX (default
# /opt/wine-stable) is the Wine whose headers and winebuild are used.
#
# dist/SHA256SUMS.txt lists the tarballs.

set -eu
umask 022
cd "$(dirname "$(readlink -f "$0")")"

binary=
if [ "${1-}" = --binary ]; then binary=1; shift; fi
ref=${1:-HEAD}
if ! commit=$(git rev-parse --verify --quiet "$ref^{commit}"); then
    echo "package.sh: no such tag or commit: $ref" >&2
    exit 1
fi
if ! version=$(git describe --tags --match 'v*' "$commit" 2>/dev/null); then
    echo "package.sh: no version tag (v*) reachable from $ref" >&2
    exit 1
fi
version=${version#v}
name=wineasio-$version

mkdir -p dist
git archive --format=tar.gz --prefix="$name/" -o "dist/$name.tar.gz" "$commit"
tarballs=("$name.tar.gz")

if [ -n "$binary" ]; then
    WINE_PREFIX=$(readlink -f "${WINE_PREFIX:-/opt/wine-stable}")
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    tar -C "$work" -xzf "dist/$name.tar.gz"
    src=$work/$name
    pkg=$work/pkg/$name-x86_64
    [ -f "$src/install.sh" ] || { echo "package.sh: $ref has no install.sh" >&2; exit 1; }

    PATH=$WINE_PREFIX/bin:$PATH make -C "$src" -f Makefile.wine11 all \
        WINE_PREFIX="$WINE_PREFIX" >"$work/build.log" 2>&1 \
        && make -C "$src/gui" launchers >>"$work/build.log" 2>&1 \
        || { cat "$work/build.log" >&2; echo "package.sh: build failed" >&2; exit 1; }

    built=$src/build_wine11
    # The Makefile ignores a failing winebuild, and without the marker Wine does
    # not load the Unix half.
    for f in wineasio64.dll wineasio.dll; do
        grep -qa 'Wine builtin DLL' "$built/$f" \
            || { echo "package.sh: $f has no builtin marker (winebuild missing?)" >&2; exit 1; }
    done

    install -d "$pkg/lib/wine/x86_64-windows" "$pkg/lib/wine/x86_64-unix" \
               "$pkg/lib/wine/i386-windows" "$pkg/bin" "$pkg/share/wineasio"
    install -m 644 "$built/wineasio64.dll" "$pkg/lib/wine/x86_64-windows/"
    install -m 644 "$built/wineasio.dll" "$pkg/lib/wine/i386-windows/"
    install -m 755 "$built/wineasio64.so" "$built/wineasio.so" "$pkg/lib/wine/x86_64-unix/"
    install -m 755 "$src/gui/wineasio-settings" "$pkg/bin/"
    install -m 644 "$src/gui/settings.py" "$src/gui/ui_settings.py" \
                   "$src/gui/wineasio-settings.exe" "$src/gui/wineasio-settings64.exe" "$pkg/share/wineasio/"
    install -m 755 "$src/install.sh" "$pkg/"
    install -m 644 "$src/README.md" "$src/CHANGELOG.md" "$src/COPYING.LIB" "$src/COPYING.GUI" "$pkg/"
    printf '%s\n' "$version" > "$pkg/VERSION"
    printf '%s\n' "$commit" > "$pkg/COMMIT"

    tar -C "$work/pkg" --sort=name --owner=0 --group=0 --numeric-owner \
        --mtime="@$(git log -1 --format=%ct "$commit")" \
        -cJf "dist/$name-x86_64.tar.xz" "$name-x86_64"
    tarballs+=("$name-x86_64.tar.xz")
    glibc=$(objdump -T "$pkg"/lib/wine/x86_64-unix/*.so | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)
    echo "dist/$name-x86_64.tar.xz: needs ${glibc/_/ } or newer"
fi

(cd dist && sha256sum "${tarballs[@]}" > SHA256SUMS.txt)
files=$(tar -tzf "dist/$name.tar.gz" | grep -vc '/$')
echo "dist/$name.tar.gz: commit $(git rev-parse --short "$commit"), $files files"
cat dist/SHA256SUMS.txt
