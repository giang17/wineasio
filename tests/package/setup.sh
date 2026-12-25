#!/bin/bash
# setup.sh - what run.sh needs, in a fresh container (Ubuntu, Fedora or Arch), as root
#
# Installs Wine (Ubuntu: WineHQ's stable package, Fedora and Arch: their own),
# jackd and the compilers of the test host, and creates the user "tester" with
# sudo. For containers and CI machines only.

set -eu
. /etc/os-release
case $ID in
    ubuntu)
        export DEBIAN_FRONTEND=noninteractive
        dpkg --add-architecture i386
        apt-get update -q
        apt-get install -y -q --no-install-recommends ca-certificates curl
        mkdir -p /etc/apt/keyrings
        curl -fsSL --retry 3 -o /etc/apt/keyrings/winehq-archive.key https://dl.winehq.org/wine-builds/winehq.key
        curl -fsSL --retry 3 -o "/etc/apt/sources.list.d/winehq-$VERSION_CODENAME.sources" \
            "https://dl.winehq.org/wine-builds/ubuntu/dists/$VERSION_CODENAME/winehq-$VERSION_CODENAME.sources"
        apt-get update -q
        # wine-stable-dev, make and git are for package.sh --binary
        apt-get install -y -q --no-install-recommends winehq-stable wine-stable-dev make git binutils \
            gcc libc6-dev gcc-mingw-w64-x86-64 gcc-mingw-w64-i686 xz-utils sudo jackd2 libjack-jackd2-dev ;;
    fedora)
        dnf -y -q install --setopt=install_weak_deps=False wine gcc mingw64-gcc mingw32-gcc \
            jack-audio-connection-kit jack-audio-connection-kit-devel xz sudo findutils procps-ng ;;
    arch)
        pacman -Syu --noconfirm --needed wine gcc mingw-w64-gcc jack2 xz sudo procps-ng ;;
    *) echo "setup.sh: no recipe for $ID" >&2; exit 1 ;;
esac
id tester >/dev/null 2>&1 || useradd -m tester
echo 'tester ALL=(ALL) NOPASSWD: ALL' > /etc/sudoers.d/tester
