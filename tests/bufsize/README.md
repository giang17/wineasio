# Buffer size test: a JACK period that is not the size of the host's buffers

`run.sh` checks what WineASIO does when JACK delivers a period that differs from the size the
host created its buffers with. That happens when the buffer size of the JACK server changes
while a stream runs, and when a host calls `CreateBuffers()` with another size than
`GetBufferSize()` reported.

The test starts a JACK server of its own with the dummy driver (`jackd -n wineasio-bufsize`),
so no audio hardware is needed and a working server is not touched. The test host writes a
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

## Requirements

- `jackd` (jackd2); the server is started and stopped by the script;
- WineASIO built and registered in the prefix (`wine regsvr32 wineasio64.dll`; for `ARCH=32`
  the 32-bit `regsvr32` with `wineasio.dll`);
- `gcc` with the JACK headers, and MinGW: `x86_64-w64-mingw32-gcc`, plus `i686-w64-mingw32-gcc`
  for the 32-bit host.

## Running

```sh
tests/bufsize/run.sh                        # 64-bit host, all three runs
ARCH=32 tests/bufsize/run.sh                # 32-bit host
MODES="follow" tests/bufsize/run.sh
WINEASIO_OUTPUT_BUFFERING=2 tests/bufsize/run.sh
WINEPREFIX=~/.wine-test WINE=/opt/wine/bin/wine tests/bufsize/run.sh
```

The host runs without a display and with `WINEASIO_CONNECT_TO_HARDWARE=off`. Logs and binaries
go to `$OUT` (default `${TMPDIR:-/tmp}/wineasio-bufsize`).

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

Not measured: PipeWire's JACK reporting another buffer size in `jack_get_buffer_size()` than the
quantum it then runs the client at. On PipeWire 1.0.5 with `clock.force-quantum` set, both
agreed (128), also with `PIPEWIRE_LATENCY=1024/48000` for the host.

## Files

| File | |
|---|---|
| `run.sh` | starts the server, builds and runs host and recording client for each run, prints the result |
| `asio_bufsize.c` | ASIO host (64- and 32-bit) with the sawtooth, the check of its output halves and the three modes |
| `jack_bufsize_ctl.c` | native JACK client: records `out_1`, changes the buffer size, reports per phase |
