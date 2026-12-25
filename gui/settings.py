#!/usr/bin/env python3
# -*- coding: utf-8 -*-

# WineASIO Settings GUI
# Copyright (C) 2020-2025 Filipe Coelho <falktx@falktx.com>
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 2 of the License, or
# any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# For a full copy of the GNU General Public License see the COPYING.GUI file

# ---------------------------------------------------------------------------------------------------------------------

import os
import re
import subprocess
import sys
import tempfile

# ---------------------------------------------------------------------------------------------------------------------

def getWineLoader():
    # Opened through ASIOControlPanel(), the panel is a fork of the host process,
    # whose executable is the wine or wine-preloader of the Wine installation that
    # runs the host. Its wine next to it has to import the settings; the regedit
    # in PATH may belong to another Wine installation than the host's prefix.
    try:
        exe = os.readlink("/proc/%d/exe" % os.getppid())
    except OSError:
        exe = ""

    unix_dir = os.path.dirname(exe)
    loader = os.path.join(unix_dir, "wine")

    if unix_dir.endswith("-unix") and os.access(loader, os.X_OK):
        return loader

    # Started by hand from a Wine installation that contains the panel: that Wine.
    # /usr and /usr/local belong to no Wine in particular, there PATH decides.
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
    loader = os.path.join(root, "bin", "wine")

    if root not in ("/usr", "/usr/local") and os.access(loader, os.X_OK):
        return loader

    return None

# Now and not when saving: the host may be closed while the panel is open.
WINE_LOADER = getWineLoader()

# ---------------------------------------------------------------------------------------------------------------------

def showStartError(message: str):
    # A host has no terminal to read stderr from, and without PyQt there is no
    # window of our own: use a dialog program of the desktop, if there is one.
    print("wineasio-settings: " + message, file=sys.stderr)

    if not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        return

    title = "WineASIO Settings"
    for command in (["kdialog", "--title", title, "--error", message],
                    ["zenity", "--error", "--no-markup", "--title", title, "--text", message],
                    ["xmessage", "-center", "-title", title, message],
                    ["notify-send", title, message]):
        try:
            if subprocess.call(command, stderr=subprocess.DEVNULL) in (0, 1):
                return
        except OSError:
            pass

try:
    from PyQt6.QtCore import pyqtSlot, QDir
    from PyQt6.QtWidgets import QApplication, QDialog, QDialogButtonBox
    QDialogButtonBox.RestoreDefaults = QDialogButtonBox.StandardButton.RestoreDefaults
    useQt6 = True
except ImportError as qt6Error:
    try:
        from PyQt5.QtCore import pyqtSlot, QDir
        from PyQt5.QtWidgets import QApplication, QDialog, QDialogButtonBox
        useQt6 = False
    except ImportError as qt5Error:
        showStartError("The settings panel needs PyQt6 or PyQt5 for Python 3 (%s).\n\n"
                       "Debian, Ubuntu, Fedora: python3-pyqt6 (Ubuntu 22.04: python3-pyqt5)\n"
                       "Arch Linux: python-pyqt6\n\n%s\n%s"
                       % (sys.executable, qt6Error, qt5Error))
        sys.exit(1)

# ---------------------------------------------------------------------------------------------------------------------

from ui_settings import Ui_WineASIOSettings

# ---------------------------------------------------------------------------------------------------------------------

BUFFER_SIZE_LIST = (16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192)

HOME = QDir.homePath()

WINEPREFIX = os.getenv("WINEPREFIX")
if not WINEPREFIX:
    WINEPREFIX = os.path.join(HOME, ".wine")

WINEASIO_PREFIX = "HKEY_CURRENT_USER\\Software\\Wine\\WineASIO"

# Environment variables the driver reads in read_config(); in a format it accepts
# they take precedence over the registry values this panel writes.
ENV_SWITCHES = ("WINEASIO_AUTOSTART_SERVER", "WINEASIO_CONNECT_TO_HARDWARE", "WINEASIO_FIXED_BUFFERSIZE")
ENV_NUMBERS  = ("WINEASIO_NUMBER_INPUTS", "WINEASIO_NUMBER_OUTPUTS", "WINEASIO_PREFERRED_BUFFERSIZE",
                "WINEASIO_OUTPUT_BUFFERING")
ENV_STRINGS  = ("WINEASIO_CLIENT_NAME",)

# ---------------------------------------------------------------------------------------------------------------------

def isWineserverRunning():
    # The name of its directory is that of init_server_dir() in Wine's ntdll
    try:
        st = os.stat(WINEPREFIX)
    except OSError:
        return False

    return os.path.exists("/tmp/.wine-%d/server-%x-%x/socket" % (os.getuid(), st.st_dev, st.st_ino))

def readValuesThroughWine():
    command = [WINE_LOADER or "wine", "reg", "query", WINEASIO_PREFIX]

    try:
        output = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, timeout=10, check=True).stdout
    except (OSError, subprocess.SubprocessError):
        return None

    return dict(re.findall(r"^ +(\S.*?) +REG_DWORD +0x([0-9a-fA-F]+)\s*$", output.decode("utf-8", "replace"), re.M))

def readValuesFromFile():
    try:
        with open(os.path.join(WINEPREFIX, "user.reg"), "r", errors="replace") as fh:
            section = fh.read().split("[Software\\\\Wine\\\\WineASIO]")[1].split("\n[")[0]
    except (OSError, IndexError):
        return {}

    return dict(re.findall(r'^"(.+?)"=dword:([0-9a-fA-F]+)\s*$', section, re.M))

def readWineASIOValues():
    # While a wineserver runs, it holds the registry and writes user.reg only every
    # 30 seconds: the file does not have what was saved a moment ago, and OK would
    # write its old values back. Without one the file is complete, and there is no
    # need to start Wine just to show the panel.
    values = readValuesThroughWine() if isWineserverRunning() else None
    return readValuesFromFile() if values is None else values

def getEnvOverrides():
    overrides = []

    for name in sorted(ENV_SWITCHES + ENV_NUMBERS + ENV_STRINGS):
        value = os.environ.get(name)
        if not value:
            continue

        # The same checks as env_switch(), env_number() and the client name in asio_pe.c
        if name in ENV_SWITCHES:
            valid = len(value) < 16 and (value.lower() in ("on", "off") or value in ("1", "0"))
        elif name in ENV_NUMBERS:
            valid = len(value) < 32 and re.fullmatch(r"\s*[+-]?[0-9]+", value) is not None
        else:
            valid = len(value) < 64

        if valid:
            overrides.append("%s=%s" % (name, value))

    return overrides

def smartHex(value: str, length: int):
  hexStr = hex(value).replace("0x","")

  if len(hexStr) < length:
      zeroCount = length - len(hexStr)
      hexStr = "%s%s" % ("0"*zeroCount, hexStr)

  return hexStr

# ---------------------------------------------------------------------------------------------------------------------
# Set-up GUI (Tweaks, WineASIO)

# Force Restart Dialog
class WineASIOSettingsDialog(QDialog, Ui_WineASIOSettings):
    def __init__(self):
        QDialog.__init__(self, None)
        self.setupUi(self)

        self.changed = False
        self.loadSettings()

        overrides = getEnvOverrides()
        if overrides:
            self.label_env_overrides.setText("Overridden by the environment:\n" + "\n".join(overrides))
        else:
            self.label_env_overrides.setVisible(False)

        self.accepted.connect(self.slot_saveSettings)
        self.buttonBox.button(QDialogButtonBox.RestoreDefaults).clicked.connect(self.slot_restoreDefaults)
        self.sb_ports_in.valueChanged.connect(self.slot_flagChanged)
        self.sb_ports_out.valueChanged.connect(self.slot_flagChanged)
        self.cb_ports_connect_hw.clicked.connect(self.slot_flagChanged)
        self.cb_jack_autostart.clicked.connect(self.slot_flagChanged)
        self.cb_jack_fixed_bsize.clicked.connect(self.slot_flagChanged)
        self.cb_jack_buffer_size.currentIndexChanged[int].connect(self.slot_flagChanged)
        self.cb_jack_output_buffering.currentIndexChanged[int].connect(self.slot_flagChanged)

    def loadSettings(self):
        values = readWineASIOValues()

        def number(key: str, default: int):
            return int(values[key], 16) if key in values else default

        ins  = number("Number of inputs", 16)
        outs = number("Number of outputs", 16)
        hw   = bool(number("Connect to hardware", 1))

        autostart     = bool(number("Autostart server", 0))
        fixed_bsize   = bool(number("Fixed buffersize", 1))
        prefer_bsize  = number("Preferred buffersize", 1024)
        out_buffering = number("Output buffering", 0)

        # As the driver: anything but 0 to 2 means 0
        if out_buffering not in (0, 1, 2):
            out_buffering = 0

        for bsize in BUFFER_SIZE_LIST:
            self.cb_jack_buffer_size.addItem(str(bsize))
            if bsize == prefer_bsize:
                self.cb_jack_buffer_size.setCurrentIndex(self.cb_jack_buffer_size.count()-1)

        self.sb_ports_in.setValue(ins)
        self.sb_ports_out.setValue(outs)
        self.cb_ports_connect_hw.setChecked(hw)

        self.cb_jack_autostart.setChecked(autostart)
        self.cb_jack_fixed_bsize.setChecked(fixed_bsize)
        self.cb_jack_output_buffering.setCurrentIndex(out_buffering)

    @pyqtSlot()
    def slot_flagChanged(self):
        self.changed = True

    @pyqtSlot()
    def slot_restoreDefaults(self):
        self.changed = True

        self.sb_ports_in.setValue(16)
        self.sb_ports_out.setValue(16)
        self.cb_ports_connect_hw.setChecked(True)

        self.cb_jack_autostart.setChecked(False)
        self.cb_jack_fixed_bsize.setChecked(True)
        self.cb_jack_buffer_size.setCurrentIndex(BUFFER_SIZE_LIST.index(1024))
        self.cb_jack_output_buffering.setCurrentIndex(0)

    @pyqtSlot()
    def slot_saveSettings(self):
        REGFILE  = 'REGEDIT4\n'
        REGFILE += '\n'
        REGFILE += '[HKEY_CURRENT_USER\\Software\\Wine\\WineASIO]\n'
        REGFILE += '"Autostart server"=dword:0000000%i\n' % int(1 if self.cb_jack_autostart.isChecked() else 0)
        REGFILE += '"Connect to hardware"=dword:0000000%i\n' % int(1 if self.cb_ports_connect_hw.isChecked() else 0)
        REGFILE += '"Fixed buffersize"=dword:0000000%i\n' % int(1 if self.cb_jack_fixed_bsize.isChecked() else 0)
        REGFILE += '"Number of inputs"=dword:000000%s\n' % smartHex(self.sb_ports_in.value(), 2)
        REGFILE += '"Number of outputs"=dword:000000%s\n' % smartHex(self.sb_ports_out.value(), 2)
        REGFILE += '"Output buffering"=dword:0000000%i\n' % self.cb_jack_output_buffering.currentIndex()
        REGFILE += '"Preferred buffersize"=dword:0000%s\n' % smartHex(int(self.cb_jack_buffer_size.currentText()), 4)

        command = [WINE_LOADER, "regedit"] if WINE_LOADER else ["regedit"]

        fd, regfile = tempfile.mkstemp(prefix="wineasio-settings-", suffix=".reg")
        with os.fdopen(fd, "w") as fh:
            fh.write(REGFILE)

        try:
            subprocess.call(command + [regfile])
        except OSError as e:
            print("wineasio-settings: cannot run %s: %s" % (command[0], e), file=sys.stderr)
        finally:
            os.unlink(regfile)

# ---------------------------------------------------------------------------------------------------------------------

if __name__ == '__main__':
    # App initialization
    app = QApplication(sys.argv)
    app.setApplicationName("WineASIO Settings")
    app.setApplicationVersion("1.0.0")
    app.setOrganizationName("falkTX")

    # Show GUI
    gui = WineASIOSettingsDialog()
    gui.show()

    # Exit properly
    ret = app.exec() if useQt6 else app.exec_()
    sys.exit(ret)

# ---------------------------------------------------------------------------------------------------------------------
