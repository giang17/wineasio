#!/bin/bash
# run.sh - what WineASIO does when the JACK period is not the size the host's
# buffers were created with.
#
# Starts a JACK server of its own with the dummy driver, runs the test host
# asio_bufsize.c against it and changes the server's buffer size while the
# stream runs: 256 -> 1024 -> 64 -> 256 frames. Three runs:
#
#   ignore     the host keeps its 256-frame buffers (a host that does not act on
#              kAsioResetRequest, or a JACK period that stays different)
#   follow     the host recreates its buffers on kAsioResetRequest, as a DAW does
#   wrongsize  the host creates buffers of twice the size GetBufferSize() reported
#
# Expected: no foreign writes and a valid heap in every run; silence instead of
# broken signal while the sizes differ; in "follow" a reset request after each
# change and unbroken signal at the new size; in "wrongsize" CreateBuffers()
# refuses the size (result -997, ASE_InvalidMode).
#
# Usage:  tests/bufsize/run.sh
#         ARCH=32 tests/bufsize/run.sh       (32-bit host, needs the 32-bit WineASIO)
#         MODES="follow" tests/bufsize/run.sh
# Environment: WINEPREFIX (default ~/.wine, WineASIO must be registered there),
#              WINE (default: wine), OUT (logs and binaries, default
#              ${TMPDIR:-/tmp}/wineasio-bufsize), ARCH (64 or 32), MODES,
#              PHASE_MS (length of a phase, default 2000).
# Needs: jackd (the server is started here, named wineasio-bufsize, and stopped
#        at the end; a working JACK server is not touched), gcc and the JACK
#        headers, x86_64-w64-mingw32-gcc (i686-w64-mingw32-gcc for ARCH=32).
# The host runs without a display, so a crash does not open a dialog, and with
# WINEASIO_CONNECT_TO_HARDWARE=off: its sawtooth only reaches the recording client.

set -u
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-${TMPDIR:-/tmp}/wineasio-bufsize}
WINE=${WINE:-wine}
PREFIX=${WINEPREFIX:-$HOME/.wine}
ARCH=${ARCH:-64}
MODES=${MODES:-ignore follow wrongsize}
PHASE_MS=${PHASE_MS:-2000}
SERVER=wineasio-bufsize
case $ARCH in
    64) CC=x86_64-w64-mingw32-gcc ;;
    32) CC=i686-w64-mingw32-gcc ;;
    *)  echo "ERROR: ARCH=$ARCH (allowed: 64, 32)"; exit 1 ;;
esac
command -v jackd >/dev/null || { echo "ERROR: jackd not found (the test needs a server of its own)"; exit 1; }

mkdir -p "$OUT"
echo "== Build"
gcc -O2 -Wall -o "$OUT/jack_bufsize_ctl" "$HERE/jack_bufsize_ctl.c" -ljack -lm || exit 1
$CC -O2 -Wall -o "$OUT/asio_bufsize$ARCH.exe" "$HERE/asio_bufsize.c" -lole32 -luuid || exit 1
echo "== Wine: $("$WINE" --version 2>/dev/null), prefix $PREFIX, host: $ARCH-bit"

export JACK_DEFAULT_SERVER=$SERVER
jackd_pid=
stop_server() {
    [ -n "$jackd_pid" ] && kill "$jackd_pid" 2>/dev/null && wait "$jackd_pid" 2>/dev/null
    jackd_pid=
}
trap stop_server EXIT

rc=0
for mode in $MODES; do
    echo "== $mode"
    log=$OUT/$mode.log ctl=$OUT/$mode.ctl stop=$OUT/$mode.stop
    rm -f "$log" "$ctl" "$stop"
    jackd -n "$SERVER" -d dummy -r 48000 -p 256 >"$OUT/$mode.jackd" 2>&1 &
    jackd_pid=$!
    sleep 1
    kill -0 "$jackd_pid" 2>/dev/null || { echo "ERROR: jackd did not start"; cat "$OUT/$mode.jackd"; exit 1; }

    winstop=$(env -u DISPLAY WAYLAND_DISPLAY=none WINEPREFIX="$PREFIX" WINEDEBUG=-all "$WINE" winepath -w "$stop" 2>/dev/null | tr -d '\r')
    [ -n "$winstop" ] || winstop="Z:$(printf '%s' "$stop" | sed 's#/#\\#g')"
    env -u DISPLAY WAYLAND_DISPLAY=none WINEPREFIX="$PREFIX" WINEDEBUG="${WINEDEBUG:-err+heap,warn+heap}" \
        WINEDLLOVERRIDES="winemenubuilder.exe=d" WINEASIO_CONNECT_TO_HARDWARE=off \
        "$WINE" "$OUT/asio_bufsize$ARCH.exe" "$winstop" "$mode" >"$log" 2>&1 &
    pid=$!
    if [ "$mode" = wrongsize ]; then
        "$OUT/jack_bufsize_ctl" "$PHASE_MS" >"$ctl" 2>&1
    else
        "$OUT/jack_bufsize_ctl" "$PHASE_MS" 1024 "$PHASE_MS" 64 "$PHASE_MS" 256 "$PHASE_MS" >"$ctl" 2>&1
    fi
    touch "$stop"
    for _ in $(seq 1 100); do kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$pid" 2>/dev/null; then echo "   ERROR: host still running, killed"; kill "$pid"; rc=1; fi
    wait "$pid"; hrc=$?
    rm -f "$stop"
    stop_server

    grep -E '^(INFO|CREATE|READY|RESET_REQUEST|RECREATE|RESULT|ERROR)' "$log" | sed 's/^/   host: /'
    grep -q '^EXIT' "$log" || { echo "   host: did not reach its end (exit status $hrc)"; rc=1; }
    n=$(grep -c -E 'err:heap|warn:heap' "$log")
    [ "$n" -gt 0 ] && { echo "   host: $n heap message(s), first:"; grep -m2 -E 'err:heap|warn:heap' "$log" | cut -c1-160 | sed 's/^/      /'; }
    sed 's/^/   jack: /' "$ctl"
done
echo "Logs: $OUT"
exit $rc
