# Buffer size test: a JACK period that is not the size of the host's buffers

`run.sh` checks what WineASIO does when JACK delivers a period that differs from the size the
host created its buffers with. That happens when the buffer size of the JACK server changes
while a stream runs, when a host calls `CreateBuffers()` with another size than
`GetBufferSize()` reported, and with PipeWire when `jack_get_buffer_size()` names another size
than the quantum the client then runs at.

The test starts a server of its own, so no audio hardware is needed and a working server is not
touched: `jackd -n wineasio-bufsize` with the dummy driver, or with `SERVER=pipewire` a PipeWire
instance with a dummy driver, no devices and a socket in a directory of the test
(`pipewire.conf`, `PIPEWIRE_RUNTIME_DIR`). The test host writes a
sawtooth that continues from one `bufferSwitch()` to the next; a native JACK client records
`out_1`, changes the server's buffer size from 256 to 1024, 64 and back to 256 frames, and
counts per phase the samples that are silent, that continue the sawtooth, and that break it.

The host also keeps a copy of what it wrote into its output halves and compares them at every
`bufferSwitch()`. The driver only reads those halves, so a difference is a write of the driver
outside the input half it was to fill (`foreign_events`, `foreign_samples`). The buffers are
created in the order input 0, output 0, input 1, output 1: an input copy longer than a half
runs into the output halves behind it.

| Run | Host |
|---|---|
| `ignore` | keeps its 256-frame buffers, whatever the driver requests |
| `follow` | on `kAsioResetRequest`: `Stop()`, `DisposeBuffers()`, `GetBufferSize()`, `CreateBuffers()` with the new size, `Start()` |
| `wrongsize` | calls `CreateBuffers()` with twice the size `GetBufferSize()` reported |
| `quantum` | `SERVER=pipewire` only: runs with `PIPEWIRE_QUANTUM=128/48000` and keeps its buffers; the server's buffer size is not changed |

In the `quantum` run PipeWire's default quantum is 256 and the host's variable forces 128.
PipeWire's libjack returns 256 from `jack_get_buffer_size()` until the client runs, and the
client then runs at 128: the case of wineasio/wineasio issue 139.

## Requirements

- `jackd` (jackd2), or `pipewire` and `pw-jack` for `SERVER=pipewire`; the server is started
  and stopped by the script;
- WineASIO built and registered in the prefix (`wine regsvr32 wineasio64.dll`; for `ARCH=32`
  the 32-bit `regsvr32` with `wineasio.dll`);
- `gcc` with the JACK headers, and MinGW: `x86_64-w64-mingw32-gcc`, plus `i686-w64-mingw32-gcc`
  for the 32-bit host.

## Running

```sh
tests/bufsize/run.sh                        # 64-bit host, all three runs
ARCH=32 tests/bufsize/run.sh                # 32-bit host
MODES="follow" tests/bufsize/run.sh
SERVER=pipewire tests/bufsize/run.sh        # PipeWire's JACK, adds the run "quantum"
WINEASIO_OUTPUT_BUFFERING=2 tests/bufsize/run.sh
WINEPREFIX=~/.wine-test WINE=/opt/wine/bin/wine tests/bufsize/run.sh
```

The host runs without a display and with `WINEASIO_CONNECT_TO_HARDWARE=off`. Logs and binaries
go to `$OUT` (default `${TMPDIR:-/tmp}/wineasio-bufsize`). With `SERVER=pipewire` the script
removes `PIPEWIRE_QUANTUM`, `PIPEWIRE_LATENCY` and `PIPEWIRE_REMOTE` from the environment of its
clients; a login environment may set a quantum for every client (Ubuntu Studio does).

## Reading the result

```
== follow
   host: RESET_REQUEST t=2563 size=256
   host: RECREATE t=2581 size=1024 result=0
   ...
   host: RESULT mode=follow size=256 cycles=2445 foreign_events=0 foreign_samples=0 ... reset_requests=3 recreations=3 heap_valid=1
   jack: PHASE 0 period=256 samples=96000 signal=96000 silent=0 discontinuities=0 starts=0 stops=0 nframes=256..256
   jack: PHASE 1 period=1024 samples=96512 signal=95488 silent=1024 discontinuities=0 starts=1 stops=1 nframes=256..1024
```

Expected in every run: `foreign_events=0` and `discontinuities=0`.

- `ignore`: phases 1 and 2 are silent (`signal=0`), with one reset request per new period;
  phase 3, back at the size of the host's buffers, is signal again.
- `follow`: a reset request and a `RECREATE` with the new size after each change, a short
  silence at each change (`starts=1 stops=1`) and unbroken signal otherwise.
- `wrongsize`: `CREATE ... result=-997` (`ASE_InvalidMode`); the host then goes on with the
  preferred size.
- `quantum`: `pref128` in the host's `INFO` line and unbroken signal at `period=128`.

A phase begins right before its buffer size change, so `nframes` can still show the previous
period for its first cycles.

## Measured

Wine 11.0 based build, jackd2 1.9.21 with the dummy driver at 48 kHz, 64-bit host, phases of
2 s, Output buffering 0:

| Run | Phase | 1.6.4 | with the period check |
|---|---|---|---|
| `ignore` | whole run | 190 foreign writes, 48640 samples | 0 |
| `ignore` | period 1024, buffers 256 | 72192 of 96512 samples silent, signal in 93 pieces | silent |
| `ignore` | period 64, buffers 256 | 1500 discontinuities | silent |
| `ignore` | period 256 again | signal, 1 discontinuity | signal, 0 discontinuities |
| `follow` | whole run | 12 foreign writes, 1536 samples; 3 resets, 0 discontinuities | 0 foreign writes; 3 resets, 0 discontinuities |
| `wrongsize` | `CreateBuffers(512)` at period 256 | accepted, 375 discontinuities | refused with -997 |

With the period check the same results were measured with a 32-bit host and, for `ignore` and
`follow`, with Output buffering 1 and 2: no foreign writes and no discontinuities.

`SERVER=pipewire`, PipeWire 1.0.5 (Ubuntu 24.04), 64-bit host, phases of 2 s, Output
buffering 0:

| Run | | 1.6.4 | with the period check |
|---|---|---|---|
| `quantum`, 6 runs | `GetBufferSize()` | 256 in 5 runs, 128 in 1 | 128 in 6 runs |
| | discontinuities per run | 750 or 751 in the 5 runs, 0 in the other | 0 in 5 runs, 1 in one |
| `ignore` | whole run | 188 foreign writes, 48128 samples | 0 |
| | period 64, buffers 256 | 1497 discontinuities | silent |
| `follow` | whole run | 194 foreign writes, 48512 samples; no reset request for the change to 1024, 8 discontinuities | 0 foreign writes; 3 resets, 0 discontinuities |
| `wrongsize` | `CreateBuffers(512)` at period 256 | accepted, 375 discontinuities | refused with -997 |

With the period check, eight further `quantum` runs of 5 s each had no discontinuity, and a
32-bit host gave the same results in all four runs. The instance of `pipewire.conf` runs
without realtime scheduling.

## Files

| File | |
|---|---|
| `run.sh` | starts the server, builds and runs host and recording client for each run, prints the result |
| `asio_bufsize.c` | ASIO host (64- and 32-bit) with the sawtooth, the check of its output halves and the three modes |
| `jack_bufsize_ctl.c` | native JACK client: records `out_1`, changes the buffer size, reports per phase |
| `pipewire.conf` | the PipeWire instance of `SERVER=pipewire` |
