#!/bin/bash
# run.sh - what WineASIO does when the JACK period is not the size the host's
# buffers were created with.
#
# Starts a server of its own, runs the test host asio_bufsize.c against it and
# changes the server's buffer size while the stream runs: 256 -> 1024 -> 64 ->
# 256 frames. The server is jackd with the dummy driver, or with SERVER=pipewire
# a PipeWire instance with a dummy driver and a socket of its own (pipewire.conf).
# The runs:
#
#   ignore     the host keeps its 256-frame buffers (a host that does not act on
#              kAsioResetRequest, or a JACK period that stays different)
#   follow     the host recreates its buffers on kAsioResetRequest, as a DAW does
#   wrongsize  the host creates buffers of twice the size GetBufferSize() reported
#   quantum    SERVER=pipewire only: the host runs with PIPEWIRE_QUANTUM=128/48000.
#              PipeWire's libjack then names 256 in jack_get_buffer_size() until
#              the client runs, and runs it at 128. No buffer size change.
#
# Expected: no foreign writes and a valid heap in every run; silence instead of
# broken signal while the sizes differ; in "follow" a reset request after each
# change and unbroken signal at the new size; in "wrongsize" CreateBuffers()
# refuses the size (result -997, ASE_InvalidMode); in "quantum" GetBufferSize()
# reports 128 (pref128 in the INFO line) and the signal is unbroken.
#
# Usage:  tests/bufsize/run.sh
#         ARCH=32 tests/bufsize/run.sh       (32-bit host, needs the 32-bit WineASIO)
#         MODES="follow" tests/bufsize/run.sh
#         SERVER=pipewire tests/bufsize/run.sh
# Environment: WINEPREFIX (default ~/.wine, WineASIO must be registered there),
#              WINE (default: wine), OUT (logs and binaries, default
#              ${TMPDIR:-/tmp}/wineasio-bufsize), ARCH (64 or 32), MODES,
#              PHASE_MS (length of a phase, default 2000), SERVER (jackd or
#              pipewire, default jackd).
# Needs: jackd, or pipewire and pw-jack for SERVER=pipewire (the server is started
#        here and stopped at the end; a working JACK server or PipeWire is not
#        touched), gcc and the JACK headers, x86_64-w64-mingw32-gcc
#        (i686-w64-mingw32-gcc for ARCH=32).
# The host runs without a display, so a crash does not open a dialog, and with
# WINEASIO_CONNECT_TO_HARDWARE=off: its sawtooth only reaches the recording client.

set -u
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-${TMPDIR:-/tmp}/wineasio-bufsize}
WINE=${WINE:-wine}
PREFIX=${WINEPREFIX:-$HOME/.wine}
ARCH=${ARCH:-64}
PHASE_MS=${PHASE_MS:-2000}
SERVER=${SERVER:-jackd}
NAME=wineasio-bufsize
case $ARCH in
    64) CC=x86_64-w64-mingw32-gcc ;;
    32) CC=i686-w64-mingw32-gcc ;;
    *)  echo "ERROR: ARCH=$ARCH (allowed: 64, 32)"; exit 1 ;;
esac
case $SERVER in
    jackd)
        command -v jackd >/dev/null || { echo "ERROR: jackd not found (the test needs a server of its own)"; exit 1; }
        MODES=${MODES:-ignore follow wrongsize}
        JACKRUN=
        export JACK_DEFAULT_SERVER=$NAME ;;
    pipewire)
        command -v pipewire >/dev/null && command -v pw-jack >/dev/null \
            || { echo "ERROR: pipewire or pw-jack not found"; exit 1; }
        MODES=${MODES:-ignore follow wrongsize quantum}
        JACKRUN=pw-jack
        # The clients find the instance through its runtime directory. A login
        # environment may set a quantum for every client (Ubuntu Studio does).
        export PIPEWIRE_RUNTIME_DIR=$OUT/pw-rt
        unset PIPEWIRE_QUANTUM PIPEWIRE_LATENCY PIPEWIRE_REMOTE ;;
    *)  echo "ERROR: SERVER=$SERVER (allowed: jackd, pipewire)"; exit 1 ;;
esac

mkdir -p "$OUT"
echo "== Build"
gcc -O2 -Wall -o "$OUT/jack_bufsize_ctl" "$HERE/jack_bufsize_ctl.c" -ljack -lm || exit 1
$CC -O2 -Wall -o "$OUT/asio_bufsize$ARCH.exe" "$HERE/asio_bufsize.c" -lole32 -luuid || exit 1
echo "== Wine: $("$WINE" --version 2>/dev/null), prefix $PREFIX, host: $ARCH-bit, server: $SERVER"

server_pid=
start_server() {
    if [ "$SERVER" = jackd ]; then
        jackd -n "$NAME" -d dummy -r 48000 -p 256 >"$1" 2>&1 &
    else
        mkdir -p "$PIPEWIRE_RUNTIME_DIR"; chmod 700 "$PIPEWIRE_RUNTIME_DIR"
        rm -f "$PIPEWIRE_RUNTIME_DIR"/pipewire-0 "$PIPEWIRE_RUNTIME_DIR"/pipewire-0.lock \
              "$PIPEWIRE_RUNTIME_DIR"/pipewire-0-manager "$PIPEWIRE_RUNTIME_DIR"/pipewire-0-manager.lock
        pipewire -c "$HERE/pipewire.conf" >"$1" 2>&1 &
    fi
    server_pid=$!
    sleep 1
    kill -0 "$server_pid" 2>/dev/null
}
stop_server() {
    [ -n "$server_pid" ] && kill "$server_pid" 2>/dev/null && wait "$server_pid" 2>/dev/null
    server_pid=
}
trap stop_server EXIT

rc=0
for mode in $MODES; do
    echo "== $mode"
    log=$OUT/$mode.log ctl=$OUT/$mode.ctl stop=$OUT/$mode.stop
    rm -f "$log" "$ctl" "$stop"
    hostmode=$mode quantum=
    if [ "$mode" = quantum ]; then
        [ "$SERVER" = pipewire ] || { echo "   skipped: needs SERVER=pipewire"; continue; }
        hostmode=ignore quantum=128/48000
    fi
    start_server "$OUT/$mode.server" || { echo "ERROR: $SERVER did not start"; cat "$OUT/$mode.server"; exit 1; }

    winstop=$(env -u DISPLAY WAYLAND_DISPLAY=none WINEPREFIX="$PREFIX" WINEDEBUG=-all WINEDLLOVERRIDES="winemenubuilder.exe=d" "$WINE" winepath -w "$stop" 2>/dev/null | tr -d '\r')
    [ -n "$winstop" ] || winstop="Z:$(printf '%s' "$stop" | sed 's#/#\\#g')"
    env -u DISPLAY WAYLAND_DISPLAY=none WINEPREFIX="$PREFIX" WINEDEBUG="${WINEDEBUG:-err+heap,warn+heap}" \
        WINEDLLOVERRIDES="winemenubuilder.exe=d" WINEASIO_CONNECT_TO_HARDWARE=off \
        ${quantum:+PIPEWIRE_QUANTUM=$quantum} \
        $JACKRUN "$WINE" "$OUT/asio_bufsize$ARCH.exe" "$winstop" "$hostmode" >"$log" 2>&1 &
    pid=$!
    if [ "$mode" = wrongsize ] || [ "$mode" = quantum ]; then
        $JACKRUN "$OUT/jack_bufsize_ctl" "$PHASE_MS" >"$ctl" 2>&1
    else
        $JACKRUN "$OUT/jack_bufsize_ctl" "$PHASE_MS" 1024 "$PHASE_MS" 64 "$PHASE_MS" 256 "$PHASE_MS" >"$ctl" 2>&1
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
