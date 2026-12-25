# Architecture

How the driver built by `Makefile.wine11` works: the two halves, the calls between them, the
two WoW64 modes of Wine and the path of one audio cycle. The legacy build (`make 32`, `make 64`,
for Wine 10.1 and earlier) is upstream's single `.dll.so` per architecture and is not described
here.

## The two halves

The driver consists of a PE file, built with MinGW-w64, and a Unix library, built with gcc,
like Wine's own builtin DLLs. The PE file cannot call Linux libraries; it reaches the Unix
library through Wine's Unix call interface.

```
  ASIO host (Windows program)
        |  COM / ASIO interface
        v
  wineasio64.dll / wineasio.dll        PE, asio_pe.c
        |  __wine_unix_call_dispatcher
        v
  wineasio64.so / wineasio.so          Unix, asio_unix.c
        |  libjack.so.0 (dlopen)
        v
  JACK server (jackd or PipeWire's JACK)
```

| File | Part |
|------|------|
| `asio_pe.c` | PE side: COM class, the ASIO methods, registry and environment, callback thread, audio buffers |
| `asio_unix.c` | Unix side: JACK client, process callback, hand-over of each cycle, start of the settings panel |
| `unixlib.h` | Shared: function numbers and one parameter structure per call |
| `wineasio.def` | Undecorated names for the exports of the 32-bit DLL |
| `ntdll_wine.def`, `ntdll_wine32.def` | Empty import libraries for ntdll; everything Wine-specific is looked up at run time |
| `Makefile.wine11` | Build, installation, registration |
| `gui/` | Settings panel (`settings.py`) and its launchers |
| `asio.c`, `main.c`, `regsvr.c`, `jackbridge.c`, `Makefile`, `Makefile.mk` | Legacy build |

### PE side

`asio_pe.c` implements the COM class `{48D0C522-BFCC-45CC-8B84-17F25F33E6E8}` and the ASIO
methods. On 32-bit, ASIO hosts call these with the thiscall convention (`this` in `ECX`); a
naked wrapper per method pushes `ECX` and jumps to the stdcall implementation.

`read_config()` sets the defaults, reads `HKEY_CURRENT_USER\Software\Wine\WineASIO` and then
lets the `WINEASIO_*` environment variables override what it found. The result travels to the
Unix side in `struct asio_config` with `Init()`.

### Unix side

`asio_unix.c` includes no JACK header. It declares the JACK types it needs and resolves the
functions from `libjack.so.0` with `dlopen()`/`dlsym()` on the first `Init()`.

A stream moves through the states Loaded, Initialized, Prepared and Running:

| Call | Effect |
|------|--------|
| `asio_init` | opens the JACK client (with `JackNoStartServer` unless Autostart server is on), registers the ports `in_1`… and `out_1`…, installs the JACK callbacks, activates the client, waits for the first process cycle (at most 500 ms) so that the buffer size is the period the client runs at and, with Connect to hardware, connects to the physical ports |
| `asio_create_buffers` | checks the size (with Fixed buffersize on only JACK's size, otherwise a power of two from 16 to 8192, which JACK is then set to), takes over the buffer pointers of the PE side and their size, marks the channels active |
| `asio_start` | resets positions and cycle counters, state Running |
| `asio_stop`, `asio_dispose_buffers`, `asio_exit` | the way back |

One line is always written to stderr by `asio_init`: `[WineASIO] Initialized: 16 in, 16 out,
48000 Hz, 256 samples`.

## The Unix call interface

`DllMain()` calls `init_wine_unix_call()`, which looks up two ntdll symbols with
`GetProcAddress()` instead of importing them:

- `__wine_unix_call_dispatcher` is exported as data, a pointer to the dispatcher. The address
  from `GetProcAddress()` is dereferenced once. A static import resolved it as a function.
- `NtQueryVirtualMemory`, to avoid the stdcall decoration (`@24`) of a 32-bit import.

`NtQueryVirtualMemory()` with the information class `MemoryWineUnixFuncs` (1000) on the DLL's
own module returns the handle of the Unix library that Wine loaded for it. A status of
`0xc0000135` there means Wine found no Unix library for this DLL. Every call is then

```c
#define UNIX_CALL(func, params) wine_unix_call(wineasio_unix_handle, unix_##func, params)
```

with a function number from `enum unix_funcs` and a pointer to that call's parameter structure.
The numbers are, in this order: `asio_init`, `asio_exit`, `asio_start`, `asio_stop`,
`asio_get_channels`, `asio_get_latencies`, `asio_get_buffer_size`, `asio_can_sample_rate`,
`asio_get_sample_rate`, `asio_set_sample_rate`, `asio_get_channel_info`, `asio_create_buffers`,
`asio_dispose_buffers`, `asio_output_ready`, `asio_get_sample_position`, `asio_get_callback`,
`asio_wait_callback`, `asio_callback_done`, `asio_control_panel`, `asio_future`.

The Unix library exports two tables, `__wine_unix_call_funcs` for 64-bit callers and
`__wine_unix_call_wow64_funcs` for 32-bit callers in the new WoW64 mode. Both list the same
functions; there are no thunks that convert a 32-bit structure. A parameter structure therefore
has to have the same layout for both callers: fields of fixed size, and addresses as `UINT64`
(`asio_handle`, `buffer_ptr[2]`), never as a native pointer.

`unixlib.h` checks this when it is compiled: a `WINEASIO_CHECK_SIZE` line per structure fixes
its size, and the header is part of the 32-bit PE, the 64-bit PE and the Unix build.

## The two WoW64 modes

A 32-bit Windows program can run in two ways, and the driver is built for one of them.

| | New WoW64 mode | Old WoW64 mode |
|---|---|---|
| Unix process of a 32-bit program | 64-bit | 32-bit |
| ntdll it maps | `x86_64-unix/ntdll.so`, plus `wow64.dll` | `i386-unix/ntdll.so` |
| Unix library the 32-bit `wineasio.dll` needs | 64-bit `x86_64-unix/wineasio.so` | 32-bit `i386-unix/wineasio.so` |
| Built by `Makefile.wine11` | yes | no |

That is why `wineasio.so`, the Unix library of the 32-bit DLL, is a 64-bit file in
`x86_64-unix/`, next to `wineasio64.so`. Both are built from `asio_unix.c` with `-m64`.

Which mode a Wine installation uses depends on how it was built and started. A Wine built
with `--enable-archs=i386,x86_64` has no `i386-unix/` and knows the new mode only. WineHQ's
`wine-stable` 11.0 with `wine-stable-i386` has `i386-unix/` and starts 32-bit programs in the
old mode; with `WINEARCH=wow64` it runs those of a 64-bit prefix in the new mode. Measured
there with a new 64-bit prefix and `tests/loopback`:

| 32-bit host | Process | Registration (`syswow64\regsvr32.exe`) | Result |
|---|---|---|---|
| default | 32-bit, `i386-unix/ntdll.so` | exit 3, `Failed to get unix library handle, status 0xc0000135` | `CoCreateInstance` fails with `0x80040154` |
| `WINEARCH=wow64` | 64-bit, `x86_64-unix/ntdll.so` | exit 0 | 30 of 30 impulses return |

## Audio buffers

`CreateBuffers()` allocates the buffers on the PE side: one block of `numChannels * 2 *
bufferSize` float samples from `_aligned_malloc()` with 64-byte alignment, two halves per
channel as ASIO's double buffering requires. A 32-bit host can only address memory below 4 GB,
and memory from the PE side is in that range; the 64-bit Unix side can use the same addresses
directly, since both sides run in one process. The pointers go to the Unix side as `UINT64` in
`struct asio_buffer_info`, and the same pointers are returned to the host in `ASIOBufferInfo`.
The sample type of every channel is `ASIOSTFloat32LSB`, JACK's own format, so the process
callback copies without converting.

## One audio cycle

Two threads take part: JACK's realtime thread, which runs `jack_process_callback()` in the Unix
library, and the callback thread that `Start()` creates on the PE side. The host's
`bufferSwitch()` is Windows code and has to run on the PE thread.

1. **JACK thread.** `jack_process_callback()` copies JACK's input into the half
   `buffer_index` of each active input channel, advances the sample position, reads the system
   time and calls `signal_cycle()`: it stores cycle number and half in one word, sets
   `buffer_switch_pending` and writes to an eventfd.
2. **Callback thread.** It sits in `asio_wait_callback`, a `poll()` on that eventfd with a
   timeout of 10 ms, so that it also notices `Stop()`. Woken, it returns the half, the cycle
   number and the time information to the PE side, which calls `bufferSwitchTimeInfo()` if the
   host answered 1 to `kAsioSupportsTimeInfo` in `CreateBuffers()`, and `bufferSwitch()`
   otherwise.
3. **Callback thread.** When the host returns, `asio_callback_done` stores the cycle number in
   `done_seq` and wakes the JACK thread with a futex.
4. **JACK thread.** `send_output()` waits in `wait_for_host()` until `done_seq` has reached the
   cycle, then copies the output half to JACK's buffers and returns. The wait has a deadline of
   two periods, at least 5 ms. A host that misses it gets silence for that cycle and
   `late_cycles` is counted; the half it may still be writing is not sent.

With `Output buffering` 0 the output of a `bufferSwitch()` therefore leaves in the JACK cycle
that delivered its input. With 1 or 2 the half sent in a cycle is the one the host filled one
or two cycles earlier, which gives the host that much more time; with 2 it is sent before the
new input is copied, because that half is about to be refilled. `GetLatencies()` reports JACK's
latency range of the first input and output port (or one and two buffer sizes if JACK reports
none) and adds `Output buffering` times the buffer size to the output.

`jack_process_callback()` stores its period as JACK's buffer size in every cycle, also while
the host is stopped; that is what `GetBufferSize()` reports with Fixed buffersize on.
What `jack_get_buffer_size()` returned in `Init()` stands only until the first cycle:
PipeWire's libjack returns its default quantum or the client's latency there until the client
runs.

A cycle whose period is not the size of the host's halves is not one of the cycles above: the
server's buffer size or PipeWire's quantum has changed. `jack_process_callback()` then copies
nothing in either direction, writes silence to JACK, does not signal a cycle and calls
`request_period_reset()`, which raises one reset
request per period size and wakes the callback thread. The host is expected to stop, dispose
its buffers and create them again with the new size. When the periods match again, the cycles
continue; with `Output buffering` 1 or 2 the halves filled before the gap are not sent.
[`tests/bufsize`](../tests/bufsize/README.md) covers this.

Details that matter when changing this path:

- The JACK thread takes no lock. What it shares with the callback thread is written with
  atomic operations, the reset request for a new period included (JACK's buffer size callback
  raises it the same way); only the notifications from JACK's other non-realtime callbacks
  (sample rate, latency, server shutdown) are kept under a mutex.
- Those notifications reach the host on the callback thread, whether or not the wait ended
  with a buffer switch: `sampleRateDidChange()`, and `asioMessage()` with `kAsioResetRequest`
  or `kAsioLatenciesChanged`.
- The callback thread takes over policy and priority of JACK's process thread in
  `asio_wait_callback`, as soon as that thread is realtime. They are read from the thread
  itself: `jack_client_real_time_priority()` returns values like -6 with PipeWire 1.0.5. A user
  without a realtime limit (`ulimit -r` 0) gets a realtime process thread through RTKit, but the
  callback thread stays at normal priority there.
- WineASIO does not call `jack_set_thread_creator()`: the process thread runs no Windows code.
  With that call, PipeWire before 1.0.8 makes the thread that opened the client realtime instead
  of the process thread when RTKit is in use (wineasio/wineasio issue 140).
- Until the callback thread has asked for its first cycle, and after it has left
  (`asio_callback_done` with `detach`), the JACK thread does not wait for it.
- `systemTime` is read from `CLOCK_BOOTTIME`, the clock behind Wine's `timeGetTime()`.

## Settings panel

`ControlPanel()` ends in `asio_control_panel`, which looks for `wineasio-settings`, forks and
executes it. The first of these is taken:

1. `bin/` of the Wine installation the Unix library was loaded from. Its root is above the
   innermost `lib` or `lib64` in the path `dladdr()` gives: `<root>/lib/wine/x86_64-unix`
   (WineHQ, Arch, a build of one's own) or `<root>/lib64/wine-wow64/wine/x86_64-unix` (Fedora).
   A panel that comes with the Wine that runs the host so wins over one installed for another.
2. `PATH`
3. `/usr/bin`, then `/usr/local/bin`

The first step is left out for a Wine in `/usr` or `/usr/local`: their `bin/` belongs to no Wine
in particular, and an old panel in `/usr/bin` would hide a newer one in `/usr/local/bin`. The
search is done before the `fork()`, because the child of a process with several threads may only
call async-signal-safe functions. If there is no panel, `ControlPanel()` returns
`ASE_NotPresent` and an `err:` line goes to stderr.

`gui/wineasio-settings` starts `share/wineasio/settings.py` next to its own `bin/`, symbolic links
resolved; the prefix that `Makefile.wine11`, `gui/Makefile` and `install.sh` write into it is used
when that file is not there.

The Windows launchers (`gui/wineasio-settings-launcher.c`) call `ControlPanel()` as well, so the
search is the same. If the driver cannot be loaded, they hand `/usr/bin/wineasio-settings` or
`/usr/local/bin/wineasio-settings` to `start.exe /unix`.

The program (`gui/settings.py`, PyQt5 or PyQt6) writes the values by importing a `.reg` file
with `regedit`. It reads them with `reg query` while a wineserver runs for `WINEPREFIX`,
because that writes `user.reg` only every 30 seconds, and from `user.reg` otherwise. The Wine
for both is determined when it starts: as a child of the host process it takes the `wine` next
to that process's executable, so the values land in the prefix of the Wine installation that
runs the host. Started by hand it uses the Wine it lies in, or the `wine` and `regedit` in
`PATH` if there is none or it is in `/usr` or `/usr/local`. Without PyQt it says so on stderr
and through `kdialog`, `zenity`, `xmessage` or `notify-send`, whichever is there.

## Registration

`DllRegisterServer()`, called by `regsvr32`, writes

- `HKLM\Software\ASIO\WineASIO` with `CLSID` and `Description`, where ASIO hosts look for
  drivers, and
- `HKCR\CLSID\{48D0C522-BFCC-45CC-8B84-17F25F33E6E8}` with `InProcServer32`.

The 32-bit driver is registered with the `regsvr32.exe` in `syswow64`; its entries are below
`WOW6432Node`, which is where 32-bit hosts look.
