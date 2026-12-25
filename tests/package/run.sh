#!/bin/bash
# run.sh - install the binary package as a user would, play through it, remove it
#
# Usage:  tests/package/run.sh dist/wineasio-<version>-x86_64.tar.xz
#
# Creates a Wine prefix of its own, unpacks the tarball, runs install.sh against
# the Wine in PATH (or $WINE), streams with tests/bufsize through a jackd of its
# own with a 64-bit and a 32-bit host, installs once more over it, uninstalls and
# checks that nothing is left. It writes into the Wine installation, so it is
# meant for a container; setup.sh prepares one. Run it as a normal user with sudo.
# Environment: WINE (default: wine), OUT (default: a new directory in /tmp).

set -u
here=$(cd "$(dirname "$0")" && pwd)
tarball=$(readlink -f "${1:?usage: run.sh <binary tarball>}")
OUT=${OUT:-$(mktemp -d /tmp/wineasio-package.XXXXXX)}
WINE=${WINE:-wine}
export WINEPREFIX=$OUT/prefix WINEDEBUG=${WINEDEBUG:--all} WAYLAND_DISPLAY=none
unset DISPLAY
fails=0
ok()   { echo "ok      $*"; }
fail() { echo "FAILED  $*"; fails=$((fails + 1)); }
check() { local what=$1; shift; if "$@" >>"$OUT/check.log" 2>&1; then ok "$what"; else fail "$what"; fi; }

mkdir -p "$OUT/pkg"
tar -C "$OUT/pkg" --strip-components=1 -xf "$tarball" || exit 1
install_sh() { "$OUT/pkg/install.sh" --wine "$(command -v "$WINE")" --prefix "$WINEPREFIX" "$@"; }
registered() { "$WINE" reg query 'HKLM\Software\ASIO\WineASIO'; }
class32() { "$WINE" reg query 'HKCR\CLSID\{48D0C522-BFCC-45CC-8B84-17F25F33E6E8}\InprocServer32' /reg:32; }

echo "== $("$WINE" --version), $(basename "$tarball")"
install_sh --no-panel >"$OUT/noprefix.log" 2>&1
[ $? -eq 2 ] && ok "without a prefix: files copied, exit status 2" || fail "without a prefix ($OUT/noprefix.log)"
install_sh --uninstall --no-panel >"$OUT/uninstall0.log" 2>&1

# The prefix is created while the driver is not in the Wine installation, as on
# a system where WineASIO is new: wineboot copies what it finds there.
WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' WINEDEBUG=err+all timeout 120 "$WINE" wineboot -i >"$OUT/wineboot.log" 2>&1
rc=$?
if [ $rc -ne 0 ] || ! timeout 60 "${WINE}server" -w || [ ! -f "$WINEPREFIX/system.reg" ]; then
    fail "wineboot created no prefix, exit status $rc:"; tail -5 "$OUT/wineboot.log"
    "${WINE}server" -k; exit 1
fi

install_sh --dry-run >"$OUT/dry.log" 2>&1
[ ! -e "$WINEPREFIX/drive_c/windows/system32/wineasio64.dll" ] && ok "--dry-run changes nothing" || fail "--dry-run"

# A prefix that another Wine used last: nobody there to confirm the update.
stamp=$WINEPREFIX/.update-timestamp
cp -p "$stamp" "$OUT/stamp"; echo 1 > "$stamp"
install_sh --no-panel </dev/null >"$OUT/otherwine.log" 2>&1
[ $? -eq 2 ] && grep -q 'another Wine' "$OUT/otherwine.log" && [ "$(cat "$stamp")" = 1 ] \
    && ok "prefix of another Wine: left alone" || fail "prefix of another Wine ($OUT/otherwine.log)"
cp -p "$OUT/stamp" "$stamp"

if install_sh | tee "$OUT/install.log" | sed 's/^/        /'; [ "${PIPESTATUS[0]}" -eq 0 ]; then ok install; else fail install; fi
check "ASIO entry in the registry" registered
lib=$(sed -n 's/^  Driver:  //p' "$OUT/install.log")
check "settings panel in PATH" command -v wineasio-settings

arches=64
if [ -d "$lib/i386-windows" ]; then
    arches='64 32'
    check "32-bit class in the registry" class32
fi
for arch in $arches; do
    (
        [ "$arch" = 32 ] && [ -f "$lib/i386-unix/ntdll.so" ] && export WINEARCH=wow64
        # bufsize/run.sh reports heap messages of Wine as well
        unset WINEDEBUG
        OUT=$OUT/stream$arch ARCH=$arch MODES=follow PHASE_MS=1000 WINE=$WINE \
            timeout 60 "$here/../bufsize/run.sh" >"$OUT/stream$arch.log" 2>&1
    )
    rc=$?
    log=$OUT/stream$arch.log
    if [ $rc -eq 0 ] && grep -q 'RESULT .*foreign_events=0 .*recreations=3 heap_valid=1' "$log" \
       && [ "$(grep -c 'PHASE [0-3] .* signal=[1-9]' "$log")" -eq 4 ]
    then ok "$arch-bit host: stream at 256, 1024, 64 and 256 frames, discontinuities: $(sed -n 's/.*discontinuities=\([0-9]*\).*/\1/p' "$log" | paste -sd' ')"
    else fail "$arch-bit host, exit status $rc:"; sed 's/^/        /' "$log"; fi
done

if install_sh >"$OUT/again.log" 2>&1; then ok "install over an installed version"; else fail "second install ($OUT/again.log)"; fi
if install_sh --uninstall >"$OUT/uninstall.log" 2>&1; then ok uninstall; else fail "uninstall ($OUT/uninstall.log)"; fi
left=$(find -L "$lib" "$WINEPREFIX/drive_c/windows" /usr/local/bin /usr/local/share -maxdepth 2 -name '*wineasio*' 2>/dev/null)
[ -z "$left" ] && ok "no files left" || fail "files left: $left"
registered >/dev/null 2>&1 && fail "registry entry left" || ok "no registry entry left"
"${WINE}server" -k 2>/dev/null
echo "== $fails failure(s), logs: $OUT"
[ "$fails" -eq 0 ]
