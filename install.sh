#!/bin/bash
# install.sh - install the WineASIO binary package into a Wine installation
#
#   ./install.sh                     into the "wine" in PATH, register in ~/.wine
#   ./install.sh --wine DIR|FILE     another Wine: its directory or its bin/wine
#   ./install.sh --prefix DIR        register in this Wine prefix (default:
#                                    $WINEPREFIX or ~/.wine)
#   ./install.sh --uninstall         remove the driver again (same options)
#
# Run it as the user who owns the Wine prefix, without sudo: it asks for sudo by
# itself when it copies into a directory that user cannot write to.
#
#   --no-register     copy the files only
#   --register-only   the prefix only: the driver is in the Wine installation
#                     already (also after "make install", and with --uninstall)
#   --no-panel        leave out the settings panel
#   --panel-dir DIR   where the panel goes (default: /usr/local)
#   --yes             do not ask, also not when this Wine would update the prefix
#   --dry-run         show what would be done and change nothing
#
# To register the driver in more prefixes, run it with --register-only and another
# --prefix. Exit status: 0 done, 1 failed, 2 files in place but not registered.

set -eu
here=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)

say()  { printf '%s\n' "$*"; }
die()  { printf 'install.sh: %s\n' "$*" >&2; exit 1; }
usage() { sed -n '2,/^$/{s/^# \{0,1\}//;p}' "$0"; }

wine_arg='' prefix=${WINEPREFIX:-$HOME/.wine} action=install
register=1 copy=1 panel=1 panel_dir=/usr/local yes='' dry=''
while [ $# -gt 0 ]; do
    case $1 in
        --wine|--prefix|--panel-dir)
            [ $# -ge 2 ] && [ -n "$2" ] || die "$1 needs a value"
            case $1 in
                --wine) wine_arg=$2 ;;
                --prefix) prefix=$2 ;;
                --panel-dir) panel_dir=$2 ;;
            esac
            shift ;;
        --uninstall) action=uninstall ;;
        --no-register) register= ;;
        --register-only) copy='' panel='' ;;
        --no-panel) panel= ;;
        --yes) yes=1 ;;
        --dry-run) dry=1 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown option: $1 (see --help)" ;;
    esac
    shift
done

[ "$(uname -m)" = x86_64 ] || die "this package is for x86_64"
[ -z "${SUDO_UID-}" ] || [ "$SUDO_UID" = 0 ] \
    || die "run it without sudo: it would register the driver in root's prefix, or leave root's files in yours"
[ -n "$copy$register" ] || die "--no-register and --register-only exclude each other"
[ -z "$copy" ] || [ -f "$here/lib/wine/x86_64-windows/wineasio64.dll" ] \
    || die "no driver next to this script. It belongs to the binary package (wineasio-<version>-x86_64.tar.xz); in the source tree use Makefile.wine11"
version=$(cat "$here/VERSION" 2>/dev/null || true)
case $prefix in /*) ;; *) prefix=$PWD/$prefix ;; esac
case $panel_dir in /*) ;; *) panel_dir=$PWD/$panel_dir ;; esac

# --- the Wine installation -------------------------------------------------------

if [ -z "$wine_arg" ]; then
    wine=$(command -v wine) || die "no wine in PATH; name one with --wine"
elif [ -d "$wine_arg" ]; then
    wine=$(readlink -f "$wine_arg")/bin/wine
else
    wine=$(readlink -f "$wine_arg")
fi
[ -x "$wine" ] || die "no Wine at $wine"

wine_version=$("$wine" --version 2>/dev/null) || die "$wine --version failed"
number=$(printf '%s\n' "$wine_version" | sed -n 's/^wine-\([0-9][0-9]*\)\.\([0-9][0-9]*\).*/\1 \2/p')
if [ -n "$number" ]; then
    read -r major minor <<<"$number"
    [ "$major" -gt 10 ] || { [ "$major" -eq 10 ] && [ "$minor" -ge 2 ]; } \
        || die "$wine_version is too old, this package needs Wine 10.2 or later (older versions: \"Legacy build\" in README.md)"
else
    say "Note: cannot read a version number from \"$wine_version\"; Wine 10.2 or later is needed"
fi

# lib/wine is where the Unix half of ntdll is: lib/wine (WineHQ, Arch, a build of
# one's own), lib64/wine-wow64/wine or lib64/wine (Fedora), lib/<triplet>/wine (Debian).
root=$(dirname "$(dirname "$(readlink -f "$wine")")")
libwine=
for d in "$root/lib/wine" "$root/lib64/wine" "$root/lib64/wine-wow64/wine" "$root/lib/x86_64-linux-gnu/wine" \
         "$root" "$root/../lib/x86_64-linux-gnu/wine"; do
    if [ -f "$d/x86_64-unix/ntdll.so" ] && [ -d "$d/x86_64-windows" ]; then
        libwine=$(readlink -f "$d"); break
    fi
done
[ -n "$libwine" ] || die "found no x86_64-unix/ntdll.so below $root; name the Wine directory with --wine"

files=(x86_64-windows/wineasio64.dll x86_64-unix/wineasio64.so)
have32=
if [ -d "$libwine/i386-windows" ]; then
    have32=1
    files+=(i386-windows/wineasio.dll x86_64-unix/wineasio.so)
fi

if [ -z "$copy" ] && [ "$action" = install ]; then
    [ -f "$libwine/x86_64-windows/wineasio64.dll" ] && [ -f "$libwine/x86_64-unix/wineasio64.so" ] \
        || die "the driver is not installed in $libwine"
    [ -f "$libwine/i386-windows/wineasio.dll" ] && [ -f "$libwine/x86_64-unix/wineasio.so" ] || have32=''
fi

say "WineASIO${version:+ $version}"
say "  Wine:    $wine ($wine_version)"
say "  Driver:  $libwine"
[ -n "$panel" ] && say "  Panel:   $panel_dir"
[ -n "$register" ] && say "  Prefix:  $prefix"
[ -n "$have32" ] || say "Note: no 32-bit part in $libwine; the driver for 32-bit hosts is left out"

# --- helpers ---------------------------------------------------------------------

# as_owner <directory> <command...>: with sudo if the user cannot write there
as_owner() {
    local dir=$1; shift
    if [ -n "$dry" ]; then say "  would run: $*"; return 0; fi
    while [ ! -e "$dir" ]; do dir=$(dirname "$dir"); done
    if [ -w "$dir" ]; then "$@"
    elif command -v sudo >/dev/null; then sudo -- "$@"
    else die "no write access to $dir and no sudo; run it as root with --no-register, then as yourself"
    fi
}

# put <mode> <source> <target>: through a new file and a rename, so that a host
# that has the old file mapped keeps it until it is restarted
put() {
    local dir; dir=$(dirname "$3")
    [ -d "$dir" ] || as_owner "$dir" mkdir -p "$dir" || die "cannot create $dir"
    as_owner "$dir" install -m "$1" "$2" "$3.new" && as_owner "$dir" mv -f "$3.new" "$3" \
        || die "cannot write $3"
}
drop() { if [ -e "$1" ]; then as_owner "$(dirname "$1")" rm -f "$1" || die "cannot remove $1"; fi; }

# The name of the distribution package a file belongs to, if there is one
owner_of() {
    [ -e "$1" ] || return 0
    if command -v dpkg-query >/dev/null; then dpkg-query -S "$1" 2>/dev/null | cut -d: -f1
    elif command -v pacman >/dev/null; then pacman -Qqo "$1" 2>/dev/null
    elif command -v rpm >/dev/null; then rpm -qf --qf '%{NAME}\n' "$1" 2>/dev/null | grep -v ' '
    fi || true
}

# Wine on the user's prefix, without a menu builder
run_wine() { WINEPREFIX=$prefix WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="${WINEDLLOVERRIDES:+$WINEDLLOVERRIDES;}winemenubuilder.exe=d" "$wine" "$@"; }

# A Wine with an i386-unix directory runs 32-bit programs in the old WoW64 mode
# unless told otherwise, and there the 32-bit driver finds no Unix library.
old_wow64=
[ -f "$libwine/i386-unix/ntdll.so" ] && old_wow64=1
run_wine32() {
    if [ -n "$old_wow64" ]; then (export WINEARCH=wow64; run_wine "$@"); else run_wine "$@"; fi
}

prefix_usable() {
    if [ ! -f "$prefix/system.reg" ]; then
        say "$prefix is not a Wine prefix yet, so the driver is not registered."
        say "Start Wine there once (WINEPREFIX=$prefix $wine wineboot), then run this script again."
        return 1
    fi
    [ -O "$prefix" ] || die "$prefix belongs to another user"
    if ! grep -q '^#arch=win64' "$prefix/system.reg"; then
        say "$prefix is a 32-bit prefix, which this package does not support."
        return 1
    fi
    # Wine updates a prefix whose .update-timestamp is not the date of its
    # wine.inf. With the wrong Wine that replaces the prefix's system files.
    local inf stamp
    for inf in "$root/share/wine/wine.inf" "$libwine/../../share/wine/wine.inf" /usr/share/wine/wine.inf; do
        [ -f "$inf" ] && break
    done
    stamp=$(tr -d '\r\n' < "$prefix/.update-timestamp" 2>/dev/null || true)     # Wine ends it with CR LF
    if [ -f "$inf" ] && [ "$stamp" != disable ] && [ "$stamp" != "$(stat -L -c %Y "$inf")" ]; then
        say "$prefix was last used with another Wine than $wine_version."
        say "Registering the driver runs this Wine there, which updates the prefix to it."
        if [ -z "$yes" ] && [ -z "$dry" ]; then
            [ -t 0 ] || { say "Not registered. Name the right Wine with --wine, or confirm with --yes."; return 1; }
            local answer
            read -r -p "Continue? [y/N] " answer
            case $answer in [yY]*) ;; *) return 1 ;; esac
        fi
    fi
}

windows=$prefix/drive_c/windows
regsvr32_64() { run_wine 'C:\windows\system32\regsvr32.exe' /s "$@" wineasio64.dll; }
regsvr32_32() { run_wine32 'C:\windows\syswow64\regsvr32.exe' /s "$@" wineasio.dll; }

# --- install ---------------------------------------------------------------------

copy_driver() {
    local f pkg
    for f in "${files[@]}"; do
        pkg=$(owner_of "$libwine/$f")
        [ -z "$pkg" ] || die "$libwine/$f belongs to the package \"$pkg\"; remove that package first"
    done

    say "Copying the driver"
    for f in "${files[@]}"; do
        case $f in *.so) put 755 "$here/lib/wine/$f" "$libwine/$f" ;;
                   *)    put 644 "$here/lib/wine/$f" "$libwine/$f" ;; esac
    done
}

check_pyqt() {
    python3 -c 'import PyQt6.QtWidgets' 2>/dev/null || python3 -c 'import PyQt5.QtWidgets' 2>/dev/null \
        || say "Note: the settings panel needs PyQt6 or PyQt5 for python3, which is not installed"
}

copy_panel() {
    local f tmp
    say "Copying the settings panel"
    for f in settings.py ui_settings.py wineasio-settings.exe wineasio-settings64.exe; do
        put 644 "$here/share/wineasio/$f" "$panel_dir/share/wineasio/$f"
    done
    tmp=$(mktemp)
    sed "s?X-PREFIX-X?$panel_dir?" "$here/bin/wineasio-settings" > "$tmp"
    put 755 "$tmp" "$panel_dir/bin/wineasio-settings"
    rm -f "$tmp"
    check_pyqt
}

do_install() {
    local rc=0 from=$here/lib/wine
    if [ -n "$copy" ]; then copy_driver; else from=$libwine; fi
    if [ -n "$panel" ]; then copy_panel
    elif [ -z "$copy" ] && [ -x "$root/bin/wineasio-settings" ]; then check_pyqt; fi    # a Wine that brings the panel
    [ -n "$register" ] || return 0
    if ! prefix_usable; then return 2; fi
    say "Registering in $prefix"
    # Wine finds a builtin module through its file in the prefix. wineboot puts it
    # there only when it creates or updates a prefix after the installation.
    put 644 "$from/x86_64-windows/wineasio64.dll" "$windows/system32/wineasio64.dll"
    [ -z "$have32" ] || put 644 "$from/i386-windows/wineasio.dll" "$windows/syswow64/wineasio.dll"
    [ -z "$dry" ] || { say "  would run: regsvr32 for the driver"; return 0; }
    if regsvr32_64; then say "  64-bit hosts: registered"
    else say "  64-bit hosts: FAILED (regsvr32 exit status $?)"; rc=1; fi
    if [ -n "$have32" ]; then
        if regsvr32_32; then say "  32-bit hosts: registered"
        else say "  32-bit hosts: FAILED (regsvr32 exit status $?)"; rc=1; fi
        [ -z "$old_wow64" ] || say "Note: with this Wine, start 32-bit hosts with WINEARCH=wow64 in the environment (see README.md)"
    fi
    return $rc
}

# --- uninstall -------------------------------------------------------------------

do_uninstall() {
    local f
    if [ -n "$register" ] && prefix_usable; then
        say "Removing the registration from $prefix"
        if [ -n "$dry" ]; then say "  would run: regsvr32 /u for the driver"
        else
            regsvr32_64 /u || say "  64-bit: was not registered"
            [ -z "$have32" ] || regsvr32_32 /u || say "  32-bit: was not registered"
        fi
        drop "$windows/system32/wineasio64.dll"
        drop "$windows/syswow64/wineasio.dll"
    fi
    if [ -n "$copy" ]; then
        say "Removing the driver"
        for f in "${files[@]}"; do
            if [ -n "$(owner_of "$libwine/$f")" ]; then say "  left in place, belongs to a package: $libwine/$f"
            else drop "$libwine/$f"; fi
        done
    fi
    if [ -n "$panel" ]; then
        say "Removing the settings panel"
        for f in settings.py ui_settings.py wineasio-settings.exe wineasio-settings64.exe; do
            drop "$panel_dir/share/wineasio/$f"
        done
        drop "$panel_dir/bin/wineasio-settings"
        if [ -d "$panel_dir/share/wineasio" ]; then
            as_owner "$panel_dir/share/wineasio" rm -rf "$panel_dir/share/wineasio/__pycache__"
            as_owner "$panel_dir/share" rmdir "$panel_dir/share/wineasio" 2>/dev/null || true
        fi
    fi
}

rc=0
if [ "$action" = install ]; then do_install || rc=$?; else do_uninstall || rc=$?; fi
case $rc in
    0) say "Done." ;;
    2) say "The files are in place, the registration is still to be done." ;;
    *) say "The files are in place, but registering failed. For details: WINEDEBUG=err+all $0 --register-only --wine $wine --prefix $prefix" ;;
esac
exit $rc
