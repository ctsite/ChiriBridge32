#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the emulator build in Espressif's QEMU (docs/testing.md).

    tools/build.sh emulator
    tools/sim/cloud.py &
    tools/emulator.py [--fresh] [--port 8033] [--log FILE]

The bridge's page is then at http://127.0.0.1:8033. The flash is a file in the
build directory and keeps what the bridge stores, until --fresh. It has a
network cable in the place of Wi-Fi, so setup starts after the Wi-Fi step.

ESP-IDF's environment must be set (tools/env.sh). Ctrl-A X ends QEMU, and
Ctrl-C right after it ends the emulator: QEMU doesn't reset the timers when
the chip restarts itself, so it is started anew each time instead.
"""
import argparse
import os
import shutil
import signal
import struct
import subprocess
import sys
import time
from pathlib import Path

FLASH = 8 << 20


def make_flash(build):
    """As the web installer writes it."""
    flash = bytearray(b"\xff" * FLASH)
    for line in (build / "flash_args").read_text().splitlines()[1:]:
        at, name = line.split()
        data = (build / name).read_bytes()
        flash[int(at, 0):int(at, 0) + len(data)] = data
    return flash


def put_app(build, flash):
    """The build's app into the slot that runs, everything else as it was."""
    with open(flash, "r+b") as f:
        at = next(int(a, 0) for a, n in (x.split() for x in (build / "flash_args").read_text().splitlines()[1:])
                  if n == "chiribridge32.bin")
        f.seek(at)
        f.write((build / "chiribridge32.bin").read_bytes())
        # The first slot again, whatever an update had chosen.
        f.seek(0xC000)
        table = f.read(0xC00)
        for i in range(0, len(table), 32):
            magic, kind, sub, offset, size = struct.unpack("<HBBII", table[i:i + 12])
            if magic == 0x50AA and (kind, sub) == (1, 0):
                f.seek(offset)
                f.write(b"\xff" * size)


def efuse_of(flash):
    """The chip's fuses, a file beside its flash; made when missing."""
    efuse = flash.with_suffix(".efuse")
    if not efuse.exists():
        sys.path.insert(0, os.environ["IDF_PATH"] + "/tools")
        from idf_py_actions.qemu_ext import QEMU_TARGETS
        efuse.write_bytes(QEMU_TARGETS["esp32s3"].default_efuse)
    return efuse


def qemu():
    """ESP-IDF's PATH has it once `idf_tools.py install qemu-xtensa` ran; any
    version it installed will do."""
    name = "qemu-system-xtensa"
    tools = Path(os.environ.get("IDF_TOOLS_PATH", Path.home() / ".espressif")) / "tools" / "qemu-xtensa"
    found = shutil.which(name) or max(tools.glob(f"*/qemu/bin/{name}"), default=None)
    if not found:
        sys.exit("QEMU is missing: idf_tools.py install qemu-xtensa")
    return str(found)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--fresh", action="store_true", help="start with an erased bridge")
    p.add_argument("--flash", type=Path, help="the flash file (default: in the build directory)")
    p.add_argument("--port", type=int, default=8033)
    p.add_argument("--log", help="write the serial console here instead of to the terminal")
    a = p.parse_args()

    build = Path(os.environ.get("CHB_BUILD_ROOT", Path(__file__).resolve().parent.parent / "build")) / "emulator"
    flash = a.flash or build / "flash.bin"
    if a.fresh or not flash.exists():
        flash.write_bytes(make_flash(build))
    else:
        put_app(build, flash)
    if a.log:
        Path(a.log).write_bytes(b"")
    serial = ["-chardev", f"file,id=con,path={a.log},append=on", "-serial", "chardev:con", "-monitor", "none",
              "-display", "none"] if a.log else ["-nographic"]
    args = [
        qemu(), "-M", "esp32s3", "-m", "8M", "-no-reboot", *serial,
        "-drive", f"file={flash},if=mtd,format=raw",
        "-drive", f"file={efuse_of(flash)},if=none,format=raw,id=efuse",
        "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
        "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true",
        "-nic", f"user,model=open_eth,hostfwd=tcp:127.0.0.1:{a.port}-:80",
        *os.environ.get("CHB_QEMU", "").split(),
    ]
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    q = None
    try:
        while True:
            q = subprocess.Popen(args, stdout=subprocess.DEVNULL if a.log else None)
            if q.wait():
                sys.exit(q.returncode)
            print("The bridge restarts", file=sys.stderr)
            time.sleep(0.3 if a.log else 1.5)
    except KeyboardInterrupt:
        pass
    finally:
        if q and q.poll() is None:
            q.terminate()
            q.wait()


if __name__ == "__main__":
    main()
