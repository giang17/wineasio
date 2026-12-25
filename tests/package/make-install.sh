#!/bin/bash
# make-install.sh - "make -f Makefile.wine11 install" from the source tree
#
# Builds the driver, installs it with and without sudo and checks that it ends up
# registered in a Wine prefix that is older than the driver, in the prefix of the
# user and not in root's, and that a failure is reported. Like run.sh it writes
# into the Wine installation: run it in a container (setup.sh, Ubuntu), as a
# normal user with sudo.
# Environment: WINE_PREFIX (default /opt/wine-stable), OUT (default: a new directory in /tmp).

set -u
src=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${OUT:-$(mktemp -d /tmp/wineasio-make.XXXXXX)}
export WINE_PREFIX=${WINE_PREFIX:-/opt/wine-stable}
export PATH=$WINE_PREFIX/bin:$PATH
export WINEDEBUG=-all WAYLAND_DISPLAY=none WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d'
unset DISPLAY WINEPREFIX
fails=0
ok()   { echo "ok      $*"; }
fail() { echo "FAILED  $*"; fails=$((fails + 1)); }
mk()   { make -C "$src" -f Makefile.wine11 WINE_PREFIX="$WINE_PREFIX" "$@"; }
registered() {
    WINEPREFIX=$1 wine reg query 'HKCR\CLSID\{48D0C522-BFCC-45CC-8B84-17F25F33E6E8}\InprocServer32' /reg:64 \
        && WINEPREFIX=$1 wine reg query 'HKCR\CLSID\{48D0C522-BFCC-45CC-8B84-17F25F33E6E8}\InprocServer32' /reg:32 \
        && WINEPREFIX=$1 wine reg query 'HKLM\Software\ASIO\WineASIO'
} >/dev/null 2>&1
expect() {      # expect <exit status> <what> <log> <command...>
    local want=$1 what=$2 log=$OUT/$3.log rc; shift 3
    "$@" >"$log" 2>&1 </dev/null; rc=$?
    if [ $rc -eq "$want" ]; then ok "$what"; else fail "$what: exit status $rc, expected $want"; sed 's/^/        /' "$log" | tail -15; fi
}

echo "== $(wine --version) in $WINE_PREFIX, prefix $HOME/.wine"
[ ! -e "$HOME/.wine" ] || { echo "ERROR: $HOME/.wine exists; the test needs a fresh user"; exit 1; }
expect 0 "build" build mk all
expect 0 "install without a prefix" noprefix mk install
grep -q 'still to be done' "$OUT/noprefix.log" && ok "  says that the registration is missing" || fail "  no word on the missing registration"
sudo rm -f "$WINE_PREFIX"/lib/wine/*/wineasio*

WINEDEBUG=err+all timeout 120 wine wineboot -i >"$OUT/wineboot.log" 2>&1
rc=$?
if [ $rc -ne 0 ] || ! timeout 60 wineserver -w || [ ! -f "$HOME/.wine/system.reg" ]; then
    fail "wineboot created no prefix, exit status $rc:"; tail -5 "$OUT/wineboot.log"
    wineserver -k; exit 1
fi
cp -a "$HOME/.wine" "$HOME/daw prefix"
expect 2 "register without the driver fails" nodriver mk register

expect 0 "install into an older prefix" install mk -j4 install
registered "$HOME/.wine" && ok "  registered, 64-bit and 32-bit" || fail "  not registered"
expect 0 "unregister" unregister mk unregister
registered "$HOME/.wine" && fail "  still registered" || ok "  not registered any more"

expect 0 "sudo make install" sudo sudo make -C "$src" -f Makefile.wine11 install WINE_PREFIX="$WINE_PREFIX"
registered "$HOME/.wine" && ok "  registered in the user's prefix" || fail "  not registered in the user's prefix"
sudo test -e /root/.wine && fail "  root got a prefix" || ok "  no prefix for root"
[ -z "$(find "$HOME/.wine" ! -user "$(id -un)" -print -quit)" ] && ok "  no files of root in the prefix" || fail "  files of root in the prefix"

expect 0 "register in another prefix, path with a space" other mk register WINEPREFIX="$HOME/daw prefix"
registered "$HOME/daw prefix" && ok "  registered" || fail "  not registered"

sudo rm "$WINE_PREFIX/lib/wine/x86_64-unix/wineasio64.so"
sudo touch "$WINE_PREFIX/lib/wine/x86_64-unix/wineasio64.so"
expect 2 "a failing regsvr32 fails the make" broken mk register
echo "== $fails failure(s), logs: $OUT"
[ "$fails" -eq 0 ]
