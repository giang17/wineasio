#!/bin/bash
# package.sh - write the source tarball of a release to dist/
#
#   ./package.sh [<tag or commit>]      default: HEAD
#
# dist/wineasio-<version>.tar.gz is "git archive" of that commit, so it holds
# exactly the tracked files under wineasio-<version>/. <version> is the tag
# without its "v", or the "git describe" name of a commit between two tags.
# dist/SHA256SUMS.txt lists the tarball.
#
# There is no binary package: Makefile.wine11 builds the driver against the
# headers of the Wine installation it is installed into (WINE_PREFIX).

set -eu
cd "$(dirname "$(readlink -f "$0")")"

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
(cd dist && sha256sum "$name.tar.gz" > SHA256SUMS.txt)

files=$(tar -tzf "dist/$name.tar.gz" | grep -vc '/$')
echo "dist/$name.tar.gz: commit $(git rev-parse --short "$commit"), $files files"
cat dist/SHA256SUMS.txt
