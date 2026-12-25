#!/bin/bash
# run.sh - install the binary package as a user would, play through it, remove it
#
# Usage:  tests/package/run.sh dist/wineasio-<version>-x86_64.tar.xz
#
# Creates a Wine prefix of its own, unpacks the tarball, runs install.sh against
# the Wine in PATH (or $WINE), streams with tests/bufsize through a jackd of its
# own with a 64-bit and a 32-bit host, installs once more over it, uninstalls and
# checks that nothing is left. Then it checks where the driver looks for the
# settings panel (panel_host.c). It writes into the Wine installation, so it is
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

# --- the settings panel ----------------------------------------------------------
# Stand-ins that write down their own path show which panel the driver started.
stand_in() { mkdir -p "$1"; printf '#!/bin/sh\necho "$0" >> "$PANEL_LOG"\n' > "$1/wineasio-settings"; chmod +x "$1/wineasio-settings"; }
x86_64-w64-mingw32-gcc -O2 -o "$OUT/panel_host64.exe" "$here/panel_host.c" -lole32 -luuid \
    && i686-w64-mingw32-gcc -O2 -static-libgcc -o "$OUT/panel_host32.exe" "$here/panel_host.c" -lole32 -luuid || fail "building panel_host.c"
wine_file=$(command -v "$WINE")
panel_host() {      # panel_host <arch> [<calls>], output in panel.out, paths of the stand-ins in panel.log
    export PANEL_LOG=$OUT/panel.log; rm -f "$PANEL_LOG"
    (
        [ "$1" = 32 ] && [ -f "$lib/i386-unix/ntdll.so" ] && export WINEARCH=wow64
        timeout 60 "$wine_file" "$OUT/panel_host$1.exe" "${2-1}" >"$OUT/panel.out" 2>&1
    )
}
opened() {          # opened <what> <path of the panel, or nothing if none is to be found>
    local got; got=$(cat "$OUT/panel.log" 2>/dev/null)
    if [ "$got" = "$2" ] && grep -q "^ControlPanel $([ -n "$2" ] && echo 0 || echo -1000)" "$OUT/panel.out"; then ok "$1"
    else fail "$1: started '$got', expected '$2'"; sed 's/^/        /' "$OUT/panel.out"; fi
}

launcher() {        # launcher <arch> <what> <path of the panel>
    local exe=wineasio-settings.exe got
    [ "$1" = 32 ] || exe=wineasio-settings64.exe
    rm -f "$PANEL_LOG"
    (
        [ "$1" = 32 ] && [ -f "$lib/i386-unix/ntdll.so" ] && export WINEARCH=wow64
        timeout 60 "$wine_file" "$OUT/pkg/share/wineasio/$exe" >"$OUT/panel.out" 2>&1
    )
    sleep 1; got=$(readlink -f "$(cat "$PANEL_LOG" 2>/dev/null)")      # start.exe goes through dosdevices
    if [ "$got" = "$3" ]; then ok "$2"; else fail "$2: started '$got', expected '$3'"; sed 's/^/        /' "$OUT/panel.out"; fi
}

# setup.sh installs no PyQt, so the installed panel starts and says what is missing.
panel_host 64
grep -q 'wineasio-settings: .* needs PyQt6 or PyQt5' "$OUT/panel.out" \
    && ok "the installed panel opens from a host and names the missing PyQt" \
    || { fail "the installed panel:"; sed 's/^/        /' "$OUT/panel.out"; }
stand_in "$OUT/in path"
case $lib in /usr/*)
    # Wine in a directory it shares with everything else: PATH decides
    sudo install -m 755 "$OUT/in path/wineasio-settings" /usr/bin/wineasio-settings
    PATH="$OUT/in path:$PATH" panel_host 64
    opened "Wine in /usr: PATH before /usr/bin" "$OUT/in path/wineasio-settings"
    sudo rm /usr/bin/wineasio-settings ;;
esac

if install_sh >"$OUT/again.log" 2>&1; then ok "install over an installed version"; else fail "second install ($OUT/again.log)"; fi
if install_sh --uninstall >"$OUT/uninstall.log" 2>&1; then ok uninstall; else fail "uninstall ($OUT/uninstall.log)"; fi
left=$(find -L "$lib" "$WINEPREFIX/drive_c/windows" /usr/local/bin /usr/local/share -maxdepth 2 -name '*wineasio*' 2>/dev/null)
[ -z "$left" ] && ok "no files left" || fail "files left: $left"
registered >/dev/null 2>&1 && fail "registry entry left" || ok "no registry entry left"

# The driver is not in the Wine installation any more. In a tree of its own, which
# WINEDLLPATH names, it takes that tree for its Wine installation.
for layout in lib/wine lib64/wine-wow64/wine; do
    root="$OUT/a wine ${layout%%/*}"
    mkdir -p "$root/$layout"
    cp -r "$OUT"/pkg/lib/wine/* "$root/$layout/"
    export WINEDLLPATH=$root/$layout
    for arch in $arches; do
        if [ $arch = 64 ]; then dll=wineasio64.dll sys=system32; else dll=wineasio.dll sys=syswow64; fi
        cp "$root/$layout"/*-windows/$dll "$WINEPREFIX/drive_c/windows/$sys/"
        (
            [ $arch = 32 ] && [ -f "$lib/i386-unix/ntdll.so" ] && export WINEARCH=wow64
            timeout 60 "$wine_file" "C:\\windows\\$sys\\regsvr32.exe" /s $dll
        ) >>"$OUT/check.log" 2>&1 || fail "registering $dll of $root"
        what="$arch-bit host, driver in <Wine>/$layout"
        rm -rf "$root/bin"
        panel_host $arch;                               opened "$what: no panel" ''
        PATH="$OUT/in path:$PATH" panel_host $arch;     opened "$what: panel in PATH" "$OUT/in path/wineasio-settings"
        stand_in "$root/bin"
        panel_host $arch;                               opened "$what: panel in <Wine>/bin" "$root/bin/wineasio-settings"
        PATH="$OUT/in path:$PATH" panel_host $arch;     opened "$what: both, that of the Wine is opened" "$root/bin/wineasio-settings"
        launcher $arch "$what: Windows launcher" "$root/bin/wineasio-settings"
    done
done
# Without the driver the launcher takes the panel from a system directory.
timeout 60 "$wine_file" 'C:\windows\system32\regsvr32.exe' /s /u wineasio64.dll >>"$OUT/check.log" 2>&1
unset WINEDLLPATH
sudo install -m 755 "$OUT/in path/wineasio-settings" /usr/local/bin/wineasio-settings
launcher 64 "Windows launcher without the driver" /usr/local/bin/wineasio-settings
sudo rm /usr/local/bin/wineasio-settings

"${WINE}server" -k 2>/dev/null
echo "== $fails failure(s), logs: $OUT"
[ "$fails" -eq 0 ]
