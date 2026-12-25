# WineASIO

WineASIO is an ASIO driver for Wine. It connects Windows audio applications to JACK or to
PipeWire's JACK, so they take part in the Linux audio graph like any other JACK client.
ASIO is the low-latency driver interface that DAWs, samplers and virtual instruments use on
Windows.

Used with FL Studio, REAPER, Native Instruments Kontakt, EZkeys and UVI Workstation, among others.

## About this fork

This repository is a fork of [wineasio/wineasio](https://github.com/wineasio/wineasio).
Upstream's latest release is 1.3.0 (July 2025); the versions from 1.4.0 on exist only here.
The fork adds:

- the PE/Unix split build that Wine 10.2 and later need (`Makefile.wine11`), with 32-bit hosts
  under the new WoW64 mode
- output in the same JACK cycle as the host's `bufferSwitch()`, with `Output buffering` to add
  one or two periods of headroom
- a settings panel that also sets `Output buffering`, is found next to the Wine that runs the
  host, saves through that Wine and lists the environment variables that override it
- [`tests/loopback`](tests/loopback/README.md), a round-trip measurement without audio hardware,
  and [`tests/bufsize`](tests/bufsize/README.md), a test of buffer size changes of the JACK server

The Wine 11 port was offered upstream in January 2026 and declined: upstream does not take
AI-assisted submissions, and this fork is developed with LLM assistance. Problems with the
versions from this repository belong in its
[issue tracker](https://github.com/giang17/wineasio/issues), not in upstream's.

## Installing the binary package

Versions from 1.6.6 on come with a binary package on the
[releases page](https://github.com/giang17/wineasio/releases), for x86_64, Wine 10.2 or later
and glibc 2.34 or later. It needs no compiler and no Wine development files:

```sh
tar -xf wineasio-<version>-x86_64.tar.xz
cd wineasio-<version>-x86_64
./install.sh                          # the "wine" in PATH, registers in $WINEPREFIX or ~/.wine
./install.sh --prefix ~/my-daw-prefix # another Wine prefix
./install.sh --wine /opt/my-wine      # another Wine installation
./install.sh --uninstall              # same options
```

Run it as the user who owns the prefix, not with `sudo`: the script asks for `sudo` where it
copies into a system directory. It installs the four driver files listed under "What gets
installed" into the Wine installation, the two DLLs also into the prefix, and the settings panel
into `/usr/local`; `--dry-run` shows the steps, `--help` lists the other options. It stops if one of
the files belongs to a package of the distribution. A prefix that another Wine used last is only
touched after confirmation, because registering there makes Wine update the prefix. After an
update of the Wine package that replaced or removed its directory, run it again.

The package is built by the workflow `.github/workflows/release.yml`; `sha256sum -c
--ignore-missing SHA256SUMS.txt` and `gh attestation verify <file> -R giang17/wineasio` check a
download.

## Building for Wine 10.2 and later

Needed: MinGW-w64 gcc for both architectures, Wine with its development files, and
`winebuild` in `PATH`.

```sh
# Debian/Ubuntu, WineHQ packages
sudo apt install gcc-mingw-w64 wine-stable wine-stable-dev

# Fedora
sudo dnf install mingw64-gcc mingw32-gcc wine-devel

# Arch Linux (wine or wine-staging; the two packages conflict)
sudo pacman -S mingw-w64-gcc wine
```

No JACK development package is needed. WineASIO includes no JACK header and loads
`libjack.so.0` at run time; using the driver needs a running JACK server (jackd or PipeWire's
JACK).

```sh
make -f Makefile.wine11 all            # both architectures; "64" or "32" for one
make -f Makefile.wine11 install        # driver, settings panel, registration; calls sudo itself
make -f Makefile.wine11 verify         # files in place, registry entries present
```

`install` copies the driver into the Wine installation under `WINE_PREFIX` (default
`/opt/wine-stable`, where the WineHQ packages live), the settings panel under `PREFIX`
(default `/usr`), and registers the driver in the Wine prefix `WINEPREFIX` names (default
`~/.wine`). Registering is done by `install.sh --register-only`, which also copies the two DLLs
into the prefix: `regsvr32` does not find them in a prefix that is older than the driver
otherwise. If there is no prefix yet, or one that another Wine used last, it says so; `make -f
Makefile.wine11 register` does the registration later.

For a self-built Wine, or one in another location, name it and put its `bin/` first in `PATH`:

```sh
PATH=/path/to/wine/bin:$PATH make -f Makefile.wine11 all WINE_PREFIX=/path/to/wine
make -f Makefile.wine11 install WINE_PREFIX=/path/to/wine
```

To register the driver in another Wine prefix:

```sh
./install.sh --register-only --wine /opt/wine-stable --prefix ~/my-daw-prefix
```

### What gets installed

| File | Content | Directory under `lib/wine/` |
|------|---------|-----------------------------|
| `wineasio64.dll` | 64-bit PE: COM/ASIO interface, registry, host callbacks | `x86_64-windows/` |
| `wineasio64.so` | its Unix library: JACK client, audio callbacks | `x86_64-unix/` |
| `wineasio.dll` | 32-bit PE | `i386-windows/` |
| `wineasio.so` | Unix library for the 32-bit PE, itself 64-bit | `x86_64-unix/` |

In the new WoW64 mode 32-bit Windows code calls 64-bit Unix libraries, so both `.so` files are
64-bit and go to `x86_64-unix/`. A Wine built for that mode alone has no `i386-unix/`
directory.

### Wine packages with a 32-bit part

A Wine installation that has `i386-unix/` (WineHQ's `wine-stable` 11.0 with `wine-stable-i386`)
starts 32-bit programs in the old WoW64 mode by default. There the 32-bit `wineasio.dll` looks
for a 32-bit Unix library, which this build does not have: the 32-bit `regsvr32` exits with 3
and `Failed to get unix library handle, status 0xc0000135`, and a 32-bit host gets
`0x80040154` (class not registered). With `WINEARCH=wow64` such an installation runs 32-bit
programs of a 64-bit prefix in the new mode, and the driver loads. `install.sh` and `make
install` register it that way; the host needs the variable as well:

```sh
WINEARCH=wow64 wine my-32-bit-host.exe
```

64-bit hosts are not affected.

How the driver works is described in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), building,
testing and debugging in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## Legacy build for Wine 10.1 and earlier

`make 32` and `make 64` are upstream's build: one `.dll` and one `.dll.so` per architecture.

```sh
# 32-bit
sudo cp build32/wineasio32.dll    /usr/lib/i386-linux-gnu/wine/i386-windows/
sudo cp build32/wineasio32.dll.so /usr/lib/i386-linux-gnu/wine/i386-unix/

# 64-bit
sudo cp build64/wineasio64.dll    /usr/lib/x86_64-linux-gnu/wine/x86_64-windows/
sudo cp build64/wineasio64.dll.so /usr/lib/x86_64-linux-gnu/wine/x86_64-unix/

wineasio-register                               # or: env WINEPREFIX=~/my-daw-prefix wineasio-register
```

The Wine directories differ between distributions. `wineasio-register` knows the files of
this build only. The fork is developed and tested on Wine 11 and later.

## Configuration

WineASIO is configured in the registry under `HKEY_CURRENT_USER\Software\Wine\WineASIO`.
Every option can be overridden by its environment variable, which takes precedence over the
registry: `on`/`off` (or `1`/`0`) for switches, decimal numbers for counts and sizes. A value
in another format is ignored.

| Registry value | Default | Environment variable | Meaning |
|----------------|---------|----------------------|---------|
| Number of inputs | 16 | `WINEASIO_NUMBER_INPUTS` | Number of JACK input ports |
| Number of outputs | 16 | `WINEASIO_NUMBER_OUTPUTS` | Number of JACK output ports |
| Autostart server | 0 (off) | `WINEASIO_AUTOSTART_SERVER` | Let libjack start a JACK server if none is running |
| Connect to hardware | 1 (on) | `WINEASIO_CONNECT_TO_HARDWARE` | Connect to the physical ports automatically |
| Fixed buffersize | 1 (on) | `WINEASIO_FIXED_BUFFERSIZE` | JACK controls the buffer size |
| Preferred buffersize | 1024 | `WINEASIO_PREFERRED_BUFFERSIZE` | Preferred buffer size (power of 2) |
| Client name | WineASIO | `WINEASIO_CLIENT_NAME` | JACK client name (at most 63 characters) |
| Output buffering | 0 | `WINEASIO_OUTPUT_BUFFERING` | Periods between the host's `bufferSwitch()` and JACK output (0–2) |

### Output buffering

- `0` (default): the JACK process callback waits for the host's `bufferSwitch()` and sends its output in the same cycle. Lowest latency; the host has to finish within one period, otherwise JACK reports an xrun, as for any JACK client.
- `1`: the output of a `bufferSwitch()` leaves one period later. The host processes in parallel with the next JACK cycle and has one more period of headroom.
- `2`: two periods later, the timing of WineASIO 1.4.0 to 1.5.0.

At 128 frames / 48 kHz the three settings add 0, 2.67 and 5.33 ms of output latency. `GetLatencies()` includes these periods, so hosts compensate recordings correctly. JACK's DSP load only contains the host's processing with `0`; with `1` and `2` that processing runs outside the JACK cycle and does not appear in the reading.

### Settings panel

The ASIO control panel button of the host ("Show ASIO Panel" in FL Studio, for instance) opens
`wineasio-settings`, a program for Python 3 with PyQt6 or PyQt5 on the Linux side (package
`python3-pyqt6` on Debian, Ubuntu and Fedora, `python3-pyqt5` on Ubuntu 22.04, `python-pyqt6` on
Arch Linux). It sets every option of the table except Client name and saves through the `regedit`
of the Wine installation that runs the host. Below the options it lists the `WINEASIO_*` variables
of its environment that the driver would accept, since these take precedence over what the panel
saves.

The driver opens the panel in the `bin/` directory of the Wine installation it belongs to, if there
is one, otherwise the first in `PATH`, `/usr/bin` and `/usr/local/bin`. A Wine in `/usr` or
`/usr/local` shares its `bin/` with everything else, so there the search starts with `PATH`.
Started by hand, a panel inside a Wine installation saves through that Wine, any other through the
`regedit` in `PATH`.

```sh
wineasio-settings                                        # from a terminal
wine /usr/local/share/wineasio/wineasio-settings64.exe   # launcher inside Wine
```

The launcher opens the panel through the driver, like the button of a host. Where the driver is not
registered, it starts `/usr/bin/wineasio-settings` or `/usr/local/bin/wineasio-settings`.

## MIDI

WineASIO carries audio only. MIDI reaches Windows applications through Wine's own ALSA MIDI
driver. To use those ports in the JACK graph, bridge them with `a2jmidid -e`; they then appear
as `a2j:` ports, the Wine side as `a2j:WINE midi driver`.

## Troubleshooting

**The host does not list the driver.** Run `make -f Makefile.wine11 verify`; register again in
the prefix the host runs in (`install.sh --register-only`, see above). A 32-bit host needs
`WINEARCH=wow64` on a Wine with a 32-bit part.

**"Unix library not found", or the DLL does not load.** Both halves have to be installed, and
the PE file has to carry the builtin marker (`Makefile.wine11` sets it, but ignores a failing
`winebuild`):

```sh
ls -la /opt/wine-stable/lib/wine/x86_64-windows/wineasio64.dll /opt/wine-stable/lib/wine/x86_64-unix/wineasio64.so
strings /opt/wine-stable/lib/wine/x86_64-windows/wineasio64.dll | grep -c 'Wine builtin DLL'   # 1, not 0
```

**No sound from a 32-bit host.** `wineasio.so` has to be the 64-bit file in `x86_64-unix/`:
`file /path/to/wine/lib/wine/x86_64-unix/wineasio.so` says "ELF 64-bit".

**No JACK ports.** `jack_lsp` shows whether JACK runs, `jack_lsp | grep -i wine` whether the
WineASIO client exists; connections are made in QjackCtl, Carla or Patchance.

**The settings panel does not open.** Start the host from a terminal: the driver says there when it
finds no `wineasio-settings`, and the panel when PyQt is missing. `python3 -c "import
PyQt6.QtWidgets"` (or `PyQt5`) checks the latter; the Python used is `/usr/bin/python3` if it exists.

## Changes and contributing

[CHANGELOG.md](CHANGELOG.md) lists every version. [CONTRIBUTING.md](CONTRIBUTING.md) describes
the development setup; changes should be tested with 32-bit and 64-bit hosts, and
[`tests/loopback`](tests/loopback/README.md) measures the round trip against a native JACK
client.

## Legal

Copyright (C) 2006 Robert Reif  
Portions copyright (C) 2007 Ralf Beck  
Portions copyright (C) 2007 Johnny Petrantoni  
Portions copyright (C) 2007 Stephane Letz  
Portions copyright (C) 2008 William Steidtmann  
Portions copyright (C) 2010 Peter L Jones  
Portions copyright (C) 2010 Torben Hohn  
Portions copyright (C) 2010 Nedko Arnaudov  
Portions copyright (C) 2011 Christian Schoenebeck  
Portions copyright (C) 2013 Joakim Hernberg  
Portions copyright (C) 2020-2023 Filipe Coelho  
Portions copyright (C) 2026 Wine 11 Port Contributors

The WineASIO library code is licensed under LGPL v2.1, see COPYING.LIB for more details.
The WineASIO settings UI code is licensed under GPL v2+, see COPYING.GUI for more details.

### ASIO SDK Note

WineASIO does **not** require the Steinberg ASIO SDK to build. All ASIO interface definitions (structures, constants, enums) are implemented independently in this project. This is legally permissible as APIs and interfaces are not copyrightable.

Older documentation (e.g., wiki pages from 2011) may mention downloading `asio.h` from Steinberg - this is no longer necessary. Since version 2.3.4 (October 2025) the ASIO SDK is dual-licensed: under Steinberg's proprietary license or under GPLv3. WineASIO contains no code from the SDK, so neither license applies to it.

ASIO is a registered trademark of Steinberg Media Technologies GmbH.
