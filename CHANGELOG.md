# Changelog

All notable changes to WineASIO will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

---

## [1.6.7] - 2026-12-25

### Added

- **The settings panel is found next to the Wine that runs the host**: `ControlPanel()` first looks
  for `bin/wineasio-settings` in the Wine installation the driver was loaded from, then, as
  before, in `PATH`, `/usr/bin` and `/usr/local/bin`. A Wine that is unpacked somewhere can bring its
  own panel that way. For a Wine in `/usr` or `/usr/local` the search is as before.
- **`tests/package` checks which panel is opened**, with the new host `panel_host.c`.

### Changed

- `wineasio-settings` finds its files relative to itself, also through a symbolic link, so that a
  directory with the panel can be moved.
- Started by hand from a Wine installation that contains it, the panel saves through that Wine
  instead of the `regedit` in `PATH`.
- `ControlPanel()` returns `ASE_NotPresent` and writes an `err:` line if there is no panel. It
  returned `ASE_OK` before and said nothing.

### Fixed

- **The settings panel showed old values for up to 30 seconds after saving**, and OK wrote them back
  over the ones just saved. It read `user.reg`, which the wineserver writes only every 30 seconds.
  While a wineserver runs, it now reads the values with `reg query`; without one it reads the file as
  before and starts no Wine. Measured with a host that opens the panel twice in a row: four of four
  values changed in the first panel were lost before, none now.
- **Without PyQt6 and PyQt5 the panel ended without a visible reason** when a host opened it. It now
  names the missing package on stderr and, if one of them is installed, through `kdialog`,
  `zenity`, `xmessage` or `notify-send`.
- **The Windows launchers did not find a panel in `/usr/local/bin`**, where `install.sh` puts it, and
  ended with exit status 0. They now open it through the driver and find what the button of a
  host finds.
- The panel used the `regedit` in `PATH` if the host was closed while the panel was open. It now
  looks up the Wine of the host when it starts.
- `tests/bufsize` and `tests/loopback` started Wine once with `winemenubuilder.exe` enabled. With a
  new prefix on a desktop that pointed file associations of the user to the test prefix.
- The search for the panel ran in the child process after `fork()`, where a host with several
  threads allows only async-signal-safe functions.

---

## [1.6.6] - 2026-12-25

The driver and the settings panel are unchanged from 1.6.5; this version is about installing them.

### Fixed

- **`make -f Makefile.wine11 install` did not register the driver** in a Wine prefix that was older
  than the driver, and still ended with "Installation complete!": the DLLs were only copied into
  the Wine installation, `regsvr32` could not load them (exit status 3), and the message was
  discarded. With `sudo make`, as the README had it, the registration ran as root and not in the
  prefix of the user. It now copies the DLLs into the prefix, runs with the Wine named by
  `WINE_PREFIX` as the user who called `sudo`, takes the prefix from `WINEPREFIX`, and a failing
  `regsvr32` fails the make.

### Added

- **Binary package** (`package.sh --binary`): the driver for 64-bit and 32-bit hosts, the settings
  panel and `install.sh` in one tarball, so that installing needs no compiler and no Wine
  development files. `install.sh` finds the Wine installation (WineHQ, Fedora and Arch packages, or
  a directory given with `--wine`), copies the files, registers the driver in a prefix and removes
  all of it again with `--uninstall`.
- **Release workflow** (`.github/workflows/release.yml`): builds the tarballs of a version tag on
  Ubuntu 22.04, tests them on four systems and attaches them to the release with a build
  provenance attestation.
- **Package test** (`tests/package`): installs the package into a prefix of its own, streams
  through it with the hosts of `tests/bufsize`, uninstalls it and checks that nothing is left.
  `make-install.sh` there checks the installation from the source tree.

---

## [1.6.5] - 2026-12-24

### Fixed

- **A JACK period that is not the size of the host's buffers** was copied into and out of them
  all the same. With a longer period the input copy wrote over the halves behind the input half,
  and past the end of the block when the half lay near it; with a shorter one only the beginning
  of each half went out. It happened when the buffer size of the JACK server changed while a stream
  ran, until the host had recreated its buffers, and for as long as a host kept buffers of
  another size. Measured with the new `tests/bufsize` and 256-frame buffers: 190 writes into
  the host's output halves in 2 s at a period of 1024, 1500 discontinuities in 2 s at a period
  of 64. Such a cycle is now output as silence, nothing is copied, `bufferSwitch()` is not
  called and the host gets one `kAsioResetRequest` per period size; `GetBufferSize()` reports
  the period JACK delivers from then on.
- **`GetBufferSize()` could name a size the client did not run at with PipeWire.** PipeWire's
  libjack returns its default quantum, or the latency the client asked for, in
  `jack_get_buffer_size()` until the client runs. `Init()` read the size before activating the
  client, and a host that asked before JACK's buffer size callback had corrected it created
  buffers of the wrong size (wineasio/wineasio issue 139). Measured with PipeWire 1.0.5, a
  default quantum of 256 and `PIPEWIRE_QUANTUM=128/48000` for the host: 256 reported in 5 of 6
  runs, with 750 or 751 discontinuities in 2 s at the period of 128. The buffer size is now the
  period of the process callback, and `Init()` waits for the first cycle, at most 500 ms: 128
  reported in 6 of 6 runs.
- **The host's `bufferSwitch()` ran without realtime priority with PipeWire.** The callback thread
  asked libjack for the priority to use, and PipeWire's `jack_client_real_time_priority()` returns
  values like -6 (1.0.5), so it stayed at normal priority while JACK's thread waited for it. It
  now takes over the scheduling of JACK's process thread. Measured with PipeWire 1.0.5 at 256
  frames, a host that computes 2 ms per cycle and two busy processes on the same CPU: 85 to 106
  discontinuities per 5 s run before, none after, in three runs each. With jackd the priority is
  the same as before.
- **`CreateBuffers()` accepted any buffer size.** As upstream, it now returns `ASE_InvalidMode`
  for a size other than JACK's while Fixed buffersize is on, and without it for a size that is
  not a power of two from 16 to 8192; `ASE_HWMalfunction` if JACK refuses the new size.
- **Notifications could be lost**: the callback thread passed a reset request, a sample rate
  change or a latency change on to the host only together with a buffer switch, but the wait
  that read them cleared them also when it ended without one.

### Added

- **Buffer size test** (`tests/bufsize`): runs a test host against a JACK server of its own with
  the dummy driver, changes the server's buffer size while the stream runs and reports writes of
  the driver outside its input halves, discontinuities of the output and the reset requests, for
  a host that ignores the request, one that recreates its buffers, and one that asks for a size
  JACK does not run at. `SERVER=pipewire` runs it against a PipeWire instance of its own and adds
  a run with a quantum forced by the host.

## [1.6.4] - 2026-12-24

### Added

- **Loopback test** (`tests/loopback`): measures the round trip through WineASIO against a native
  JACK client over a JACK-internal loop, without audio hardware, for 64- and 32-bit hosts and each
  Output buffering setting; also reports `GetLatencies()`, swallowed cycles and `systemTime`.
  With PipeWire's JACK the loop goes through a relay client, since PipeWire passes no data over a
  link from a client to itself.

### Fixed

- **`CreateBuffers()` with a 32-bit host**: the parameter structure of the call held a native
  pointer, so it was 24 bytes for the 32-bit DLL and 32 bytes for the Unix library, with the
  result at different offsets. The Unix side wrote the result 4 bytes behind the structure of
  the 32-bit caller, and a 32-bit host always got `ASE_OK`: for an input channel that does not
  exist, 0 instead of `ASE_InvalidParameter`. The address is a `UINT64` now, and `unixlib.h`
  checks the size of every structure in the 32-bit PE, 64-bit PE and Unix build.
  `tests/test_create_buffers_result.c` covers the case.

### Changed

- **Documentation**: `docs/ARCHITECTURE.md` replaces `WINE11_PORTING.md`,
  `WINE11_WOW64_ARCHITECTURE.md` and `WINE11_WOW64_32BIT_SOLUTION.md` and describes the current
  callback path, both WoW64 modes of Wine and the Unix call tables; `docs/DEVELOPMENT.md` is
  rewritten. The README names its relation to upstream and says what a Wine installation with a
  32-bit part (`i386-unix/`) needs for 32-bit hosts: `WINEARCH=wow64`.
- **`package.sh`** writes the source tarball of a tag or commit with `git archive`, named after
  the version tag, and its checksum. The script of 1.4.0 copied a fixed list of files, several of
  which no longer exist, and its binary package installed the 64-bit Unix library of the 32-bit
  DLL to `i386-unix/`; the binary package is gone.

---

## [1.6.3] - 2026-10-08

### Changed

- **Settings panel**: sets `Output buffering` and lists the `WINEASIO_*` environment variables
  that override its values. Opened from the host, it saves through the `regedit` of the Wine
  installation that runs the host. The driver is unchanged from 1.6.2.

---

## [1.6.2] - 2026-10-08

### Fixed

- **Environment overrides**: the `WINEASIO_*` variables documented in the README are read after
  the registry and take precedence (before, only `WINEASIO_OUTPUT_BUFFERING` was read).
- **Autostart server**: read from the registry and the environment; when on, libjack starts a
  server that is not running.
- **Preferred buffer size**: a value that is not a power of two between 16 and 8192 becomes 1024,
  as upstream.

---

## [1.6.1] - 2026-10-08

### Fixed

- **`Fixed buffersize` defaults to on** when the registry has no value, so JACK owns the buffer
  size. Since 1.4.0 a host could pick its own size, and WineASIO asked JACK to switch the whole
  server to it.

---

## [1.6.0] - 2026-10-08

### Fixed

- **Synchronous buffer switch**: the host's output leaves in the same JACK cycle as its
  `bufferSwitch()`. Since 1.4.0 it reached JACK two periods later, and `GetLatencies()` did not
  include those periods. Round trip through a JACK-internal loop: 1 period instead of 3, the same
  as a native JACK client.
- **Time info mode**: `CreateBuffers()` asks `kAsioSupportsTimeInfo` and `kAsioSupportsTimeCode`,
  so hosts that support it get `bufferSwitchTimeInfo()`; the `ASIOTime` layout follows the SDK.
- **`systemTime`** is read from `CLOCK_BOOTTIME`, the clock behind Wine's `timeGetTime()`.

### Added

- **Output buffering** (`HKCU\Software\Wine\WineASIO\Output buffering` or
  `WINEASIO_OUTPUT_BUFFERING`): 0 (default) sends the output in the same cycle, 1 and 2 give the
  host one or two periods of headroom and report them in `GetLatencies()`.

---

## [1.5.0] - 2026-04-05

### Fixed

- Lock-free atomics instead of a mutex in the JACK realtime thread, eventfd signaling instead of
  `Sleep(1)` polling, a JACK shutdown callback, memory leaks in `DisposeBuffers()` and in the
  init error paths, null-pointer guards after `jack_port_register()`.
- `fork()` instead of `vfork()` for the settings panel, no `mlockall(MCL_FUTURE)` for the host
  process, 64-byte aligned buffers.
- `GetSamplePosition()` returns the high word (it was 0, so the position wrapped after about
  25 hours at 48 kHz); no double buffer switch priming in `Start()`.

---

## [1.4.4] - 2026-01-31

### Removed

- **JACK MIDI ports** - Removed unused MIDI infrastructure from WineASIO
  - The `WineASIO:midi_in` and `WineASIO:midi_out` JACK ports were non-functional placeholders
  - They were not connected to the Windows MIDI API, so DAWs could not use them
  - Wine's built-in `winealsa.drv` already provides full MIDI support via ALSA
  - Use `a2jmidid -e` to bridge ALSA MIDI devices to JACK for MIDI routing

### Changed

- **README.md**: Updated MIDI section to explain proper MIDI usage with Wine
  - Documented that Wine's `winealsa.drv` handles MIDI (not WineASIO)
  - Added instructions for using `a2jmidid` to bridge MIDI to JACK

---

## [1.4.3] - 2026-01-28

### Fixed

- Debug traces removed from the JACK realtime callback and the callback polling thread, where
  they caused xruns; debug output only with `-DWINEASIO_DEBUG`.

---

## [1.4.2] - 2026-01-21

### Fixed

- **CRITICAL: Wine 11 WoW64 32-bit support now fully working**
  - Discovered that in Wine 11 WoW64, 32-bit PE DLLs use 64-bit Unix libraries
  - Unix `.so` for 32-bit PE must be built with `-m64` (not `-m32`)
  - Unix `.so` for 32-bit PE must be installed to `x86_64-unix/` (not `i386-unix/`)
  - Audio buffers now allocated on PE side to solve address space mismatch

### Changed

- **Makefile.wine11**: Corrected build flags for WoW64 architecture
  - 32-bit PE DLL (`wineasio.dll`) built with `-m32`
  - Unix library for 32-bit PE (`wineasio.so`) built with `-m64`
  - Installation now correctly places `wineasio.so` in `x86_64-unix/`

- **asio_pe.c**: Audio buffer allocation moved to PE side
  - Buffers allocated using `HeapAlloc()` on Windows side
  - Fixes address space incompatibility between 32-bit PE and 64-bit Unix

- **asio_unix.c**: JACK callback updated to use PE-allocated buffers
  - Now uses `pe_buffer[]` instead of `audio_buffer`
  - Proper memory access across WoW64 boundary

### Added

- **Documentation**:
  - `docs/WINE11_WOW64_ARCHITECTURE.md` - Detailed architecture explanation
  - `docs/WINE11_WOW64_32BIT_SOLUTION.md` - Problem analysis and solution
  - `.rules` - Project rules and quick reference for developers

- **Test Programs**:
  - `test_asio_interactive.c` - Interactive test keeping JACK connection open
  - `test_asio_start.c` - Full ASIO pipeline test
  - `test_asio_thiscall.c` - Thiscall convention verification
  - `test_asio_extended.c` - Extended API testing
  - `TEST_PROGRAMS_README.md` - Documentation for test programs

### Tested

Successfully tested with:
- REAPER 32-bit
- REAPER 64-bit
- Garritan CFX Lite (32-bit)
- FL Studio 2025
- Custom test programs

### Technical Details

**Wine 11 WoW64 Architecture Discovery:**

```
┌─────────────────────────────────────────────────────────────┐
│ 32-bit PE DLL (wineasio.dll)                                │
│   - Runs in emulated 32-bit address space                   │
│   - Addresses: 0x00000000 - 0x7FFFFFFF                      │
└─────────────────────┬───────────────────────────────────────┘
                      │ __wine_unix_call() with WoW64 thunking
                      ▼
┌─────────────────────────────────────────────────────────────┐
│ 64-bit Unix .so (wineasio.so in x86_64-unix/)               │
│   - Runs in native 64-bit address space                     │
│   - MUST be built with -m64, NOT -m32!                      │
└─────────────────────────────────────────────────────────────┘
```

**Key insight:** In Wine 11 WoW64, there is NO `i386-unix/` directory for system libraries. All Unix libraries are 64-bit, even those serving 32-bit PE DLLs.

---

## [1.4.1] - 2026-01-20

### Added

- **test_asio_minimal.c** - Diagnostic tool to verify WineASIO works independently

### Changed

- Documentation cleanup - Removed temporary debug files

### Fixed

- Documentation accuracy - Updated all dates to 2026

---

## [1.4.0] - 2026-01-20

### Added

#### Wine 11 Support
- **Complete Wine 11 compatibility** with new PE/Unix split architecture
- New build system (`Makefile.wine11`) for Wine 10.2+ and Wine 11
- Separate PE (Windows) and Unix (Linux) code modules
  - `asio_pe.c` - PE-side COM/ASIO interface
  - `asio_unix.c` - Unix-side JACK integration
  - `unixlib.h` - Interface definitions
- Modern `__wine_unix_call` interface for PE↔Unix communication

#### JACK MIDI (removed in 1.4.3)
- ~~JACK MIDI port creation: `WineASIO:midi_in` and `WineASIO:midi_out`~~
- ~~Automatic MIDI port registration when connecting to JACK~~
- Note: Removed in 1.4.3 - use Wine's `winealsa.drv` + `a2jmidid` for MIDI

#### Settings GUI
- Native Linux settings panel with PyQt5/PyQt6
- Launch from DAW via "Show ASIO Panel" button
- Windows launcher executables

### Changed

- Build system completely rewritten for Wine 11+ compatibility
- PE DLLs built with MinGW-w64 cross-compiler
- Unix libraries built as separate ELF shared objects
- Installation paths updated for Wine 11 directory structure

### Fixed

- Buffer handling race conditions in audio callback
- Memory leaks in JACK port management
- Proper cleanup on driver shutdown

---

## [1.3.0] - 2023

- Make GUI settings panel compatible with PyQt6 or PyQt5
- Load libjack.so.0 dynamically at runtime
- Remove useless -mnocygwin flag
- Remove dependency on asio headers

---

## [1.2.0] - 2023

- Fix compatibility with Wine > 8
- Add wineasio-register script

---

## [1.1.0] - 2022

- Various bug fixes
- Fix compatibility with Wine > 6.5

---

## [1.0.0] - 2020

- Add packaging script
- Fix control panel startup
- Fix code to work with latest Wine
- Add custom GUI for WineASIO settings

---

[Unreleased]: https://github.com/giang17/wineasio/compare/v1.6.7...HEAD
[1.6.7]: https://github.com/giang17/wineasio/releases/tag/v1.6.7
[1.6.6]: https://github.com/giang17/wineasio/releases/tag/v1.6.6
[1.6.5]: https://github.com/giang17/wineasio/releases/tag/v1.6.5
[1.6.4]: https://github.com/giang17/wineasio/releases/tag/v1.6.4
[1.6.3]: https://github.com/giang17/wineasio/releases/tag/v1.6.3
[1.6.2]: https://github.com/giang17/wineasio/releases/tag/v1.6.2
[1.6.1]: https://github.com/giang17/wineasio/releases/tag/v1.6.1
[1.6.0]: https://github.com/giang17/wineasio/releases/tag/v1.6.0
[1.5.0]: https://github.com/giang17/wineasio/releases/tag/v1.5.0
[1.4.4]: https://github.com/giang17/wineasio/releases/tag/v1.4.4
[1.4.3]: https://github.com/giang17/wineasio/releases/tag/v1.4.3
[1.4.2]: https://github.com/giang17/wineasio/releases/tag/v1.4.2
[1.4.1]: https://github.com/giang17/wineasio/releases/tag/v1.4.1
[1.4.0]: https://github.com/giang17/wineasio/releases/tag/v1.4.0
[1.3.0]: https://github.com/wineasio/wineasio/releases/tag/v1.3.0