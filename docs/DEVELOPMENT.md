# Development

Building, testing and debugging the driver. How it works is described in
[ARCHITECTURE.md](ARCHITECTURE.md); the packages to install and the installation itself are in
the [README](../README.md).

## Building

```sh
make -f Makefile.wine11 all      # or "64" / "32"
make -f Makefile.wine11 debug    # prints the paths and checks the tools and Wine headers
make -f Makefile.wine11 clean
```

`build_wine11/` then holds

| File | Built with | Checked with |
|------|-----------|--------------|
| `wineasio64.dll` | `x86_64-w64-mingw32-gcc -m64` | `file`: PE32+ |
| `wineasio64.so` | `gcc -m64` | `file`: ELF 64-bit |
| `wineasio.dll` | `i686-w64-mingw32-gcc -m32`, `wineasio.def`, `-static-libgcc` | `file`: PE32 |
| `wineasio.so` | `gcc -m64` | `file`: ELF 64-bit |

Both `.so` files are 64-bit, see "The two WoW64 modes" in the architecture document. The Unix
side is compiled against the Wine headers below `WINE_PREFIX` (default `/opt/wine-stable`); for
another Wine, pass `WINE_PREFIX=/path/to/wine` and have its `bin/` first in `PATH`, since
`winebuild` is taken from there.

Three properties of the result are worth checking after a change to the build:

```sh
# both PE files carry the builtin marker (the Makefile ignores a failing winebuild)
strings build_wine11/wineasio64.dll | grep -c 'Wine builtin DLL'      # 1
strings build_wine11/wineasio.dll   | grep -c 'Wine builtin DLL'      # 1

# the 32-bit DLL imports no GCC runtime DLL and exports undecorated names
i686-w64-mingw32-objdump -p build_wine11/wineasio.dll | grep 'DLL Name'      # ADVAPI32, KERNEL32, msvcrt
i686-w64-mingw32-objdump -p build_wine11/wineasio.dll | grep DllRegisterServer

# the Unix library exports both call tables
nm -D build_wine11/wineasio.so | grep __wine_unix_call
```

The legacy build (`make 32`, `make 64`) is upstream's and produces `build32/wineasio32.dll.so`
and `build64/wineasio64.dll.so`. The fork is developed and tested with the `Makefile.wine11`
build.

### Packages

```sh
./package.sh v1.2.3              # source tarball of a tag, in dist/
./package.sh --binary v1.2.3     # and the binary package
```

Both are made from `git archive` of the commit, not from the working tree. The binary package is
not tied to the Wine it was built with (tested with 11.0 and 11.23): the PE files look up the
Unix call dispatcher in ntdll at run time, and the Unix libraries link only against libc. It
needs the glibc of the system it was built on or a newer one, which is why the release workflow
builds on Ubuntu 22.04.

`.github/workflows/release.yml` builds and tests on request (`workflow_dispatch`) and attaches the
tarballs to the release of the tag when `publish` is set.

## Testing

### Package test

[`tests/package/run.sh`](../tests/package/run.sh) installs a binary package with its `install.sh`,
streams through it and removes it. It writes into the Wine installation, so run it in a container;
`setup.sh` prepares one (Ubuntu, Fedora or Arch) and creates the user `tester`:

```sh
docker run --rm -it -v "$PWD":/w:ro fedora:latest bash
/w/tests/package/setup.sh
su - tester -c 'cp -r /w/tests /w/dist . && tests/package/run.sh dist/wineasio-*-x86_64.tar.xz'
```

`tests/package/make-install.sh` does the same for `make -f Makefile.wine11 install` (Ubuntu, from a
copy of the source tree, with a user who has no `~/.wine` yet).

### Loopback test

[`tests/loopback`](../tests/loopback/README.md) is the test to run after a change to the audio
path. It needs no audio hardware: a test host sends impulses through WineASIO and a
JACK-internal loop and counts the samples until they return, a native JACK client does the same
as the control case. With jackd, a separate dummy server keeps it away from a server that is in
use:

```sh
jackd -n lbtest -d dummy -r 48000 -p 256 &
JACK_DEFAULT_SERVER=lbtest tests/loopback/run.sh              # 64-bit host
JACK_DEFAULT_SERVER=lbtest ARCH=32 tests/loopback/run.sh      # 32-bit host
JACK_DEFAULT_SERVER=lbtest WINEASIO_OUTPUT_BUFFERING=1 tests/loopback/run.sh
```

Expected: `lost=0`, `stray=0`, `gaps=0`, and "added by WineASIO" equal to the Output buffering
setting in periods. `WINE` and `WINEPREFIX` select the Wine installation and the prefix; the
driver has to be registered in that prefix for the architecture under test.

On a Wine installation that has `i386-unix/`, a 32-bit host needs `WINEARCH=wow64`, for the
registration as well as for the run.

### Buffer size test

[`tests/bufsize`](../tests/bufsize/README.md) checks the case the loopback test leaves out: a
JACK period that is not the size of the host's buffers. It starts its own `jackd` with the dummy
driver and changes that server's buffer size while the stream runs:

```sh
tests/bufsize/run.sh                        # 64-bit host
ARCH=32 tests/bufsize/run.sh                # 32-bit host
SERVER=pipewire tests/bufsize/run.sh        # against a PipeWire instance of its own
```

Expected: `foreign_events=0` and `discontinuities=0` in every run, and `result=-997` for the
`CreateBuffers()` call with the wrong size.

### Test programs

The programs in `tests/` are small 32-bit ASIO hosts from the work on 32-bit support. They
call the driver through COM and print what it answers:

| Program | What it does |
|---------|--------------|
| `test_asio_minimal.c` | loads the driver and calls `Init()` |
| `test_asio_thiscall.c` | calls the methods with the thiscall convention, as ASIO hosts do |
| `test_asio_start.c` | goes as far as `Start()` |
| `test_asio_extended.c` | `CreateBuffers()`, `Start()`, `Stop()` and the callbacks |
| `test_asio_interactive.c` | keeps the JACK client open until Enter is pressed, for a look at the ports |

```sh
i686-w64-mingw32-gcc -o test_asio_minimal.exe tests/test_asio_minimal.c -lole32 -luuid
wine test_asio_minimal.exe
```

`test_create_buffers_result.c` builds for both architectures. It asks `CreateBuffers()` for a
channel that does not exist and expects `ASE_InvalidParameter`, then for input 0 and output 0
and expects `ASE_OK`; it prints `PASS` or `FAIL` and exits with 0 or 1. It needs a running JACK
server, like the loopback test.

### Hosts

A change to the driver should be tried with at least one 64-bit and one 32-bit host, and the
settings panel opened from a host once (`ControlPanel()` starts it from the Unix side).
`tests/package/panel_host.c` is a host that does only that; `tests/package/run.sh` uses it to check
which `wineasio-settings` is started.

## Debugging

### Output of the driver

Neither half uses Wine's debug channels; `WINEDEBUG=+asio` has no effect on this build (the
legacy `asio.c` has the channel `asio`). The driver writes to stderr:

- always: `wineasio:err:` lines and, from `Init()`, `[WineASIO] Initialized: …`;
- with `-DWINEASIO_DEBUG`: `wineasio:trace:` and `wineasio:warn:` lines of both halves;
- with `-DWINEASIO_DBG_STDERR`: `[WineASIO-DBG]` lines for the start of the PE side
  (`DllMain()`, `init_wine_unix_call()`).

Add the define to the `PE_CFLAGS` and `UNIX_CFLAGS` lines of `Makefile.wine11`. Passing
`UNIX_CFLAGS+=…` on the make command line replaces the Makefile's flags instead of extending
them. Tracing costs time in the audio path; a build with it is for finding a problem, not for
measuring.

### Loading and registration

```sh
WINEDEBUG=+loaddll wine regsvr32 wineasio64.dll 2>&1 | grep -i wineasio
WINEDEBUG=+loaddll wine "$WINEPREFIX/drive_c/windows/syswow64/regsvr32.exe" wineasio.dll 2>&1 | grep -i wineasio

wine reg query 'HKLM\Software\ASIO\WineASIO'
wine reg query 'HKLM\Software\WOW6432Node\ASIO\WineASIO'
```

| Symptom | Cause |
|---------|-------|
| `Failed to get unix library handle, status 0xc0000135` | Wine found no Unix library for the DLL: the `.so` is missing from `x86_64-unix/`, or a 32-bit host runs in the old WoW64 mode (remedy: `WINEARCH=wow64`) |
| `CoCreateInstance` returns `0x80040154` | the driver is not registered for the host's architecture in this prefix |
| `Library libgcc_s_dw2-1.dll … not found` | the 32-bit DLL was linked without `-static-libgcc` |
| the files are in place, the Unix library is still not loaded | the builtin marker is missing, see the check above |
| JACK client and ports exist, the host gets no cycles | compare with the loopback test, which separates the driver from the host |

## Adding a Unix call

1. `unixlib.h`: add `unix_asio_<name>` to `enum unix_funcs`, before `unix_funcs_count`, and a
   `struct asio_<name>_params`. Use fields of fixed size only and `UINT64` for addresses, so
   the structure is the same for a 32-bit and a 64-bit caller, and add a `WINEASIO_CHECK_SIZE`
   line with its size; the build fails if a caller sees another size.
2. `asio_unix.c`: write `static NTSTATUS asio_<name>(void *args)` and add it at the same
   position to both `__wine_unix_call_funcs` and `__wine_unix_call_wow64_funcs`. A `C_ASSERT`
   after each table fails the build if a table and the enum differ in length.
3. `asio_pe.c`: fill the structure and call `UNIX_CALL(asio_<name>, &params)`.

## References

- Wine's Unix call interface: `include/wine/unixlib.h` in the [Wine source](https://gitlab.winehq.org/wine/wine)
- [JACK API](https://jackaudio.org/api/)
- [wineasio/wineasio](https://github.com/wineasio/wineasio), the upstream of this fork

## License

The library is licensed under LGPL v2.1 ([COPYING.LIB](../COPYING.LIB)), the settings panel
under GPL v2+ ([COPYING.GUI](../COPYING.GUI)).
