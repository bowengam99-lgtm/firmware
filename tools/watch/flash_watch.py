#!/usr/bin/env python3
"""Build and/or flash Bruce (with the watch home screen) onto a LilyGo T-Watch S3 / S3 Plus.

Usage (from anywhere inside the repo):
    python tools/watch/flash_watch.py              # flash the existing build, or build first if none
    python tools/watch/flash_watch.py --build      # force a fresh build, then flash
    python tools/watch/flash_watch.py --bin my.bin # flash a prebuilt merged .bin (e.g. from CI)
    python tools/watch/flash_watch.py --port COM5  # pick the serial port yourself

Needs Python 3.8+. esptool, pyserial and PlatformIO are installed automatically with pip if missing.
The merged Bruce-<env>.bin is written at flash offset 0x0 (ESP32-S3). Bruce's own settings live in the
filesystem partition and are kept, but the NVS partition is overwritten, so the watch PIN and the step
history are reset each time you flash (you will be asked to create a new PIN on first boot).
"""
import argparse
import importlib
import subprocess
import sys
from pathlib import Path

ENV = "lilygo-t-watch-s3"
ROOT = Path(__file__).resolve().parents[2]
DEFAULT_BIN = ROOT / f"Bruce-{ENV}.bin"
ESPRESSIF_VID = 0x303A


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    return subprocess.call([str(c) for c in cmd], **kw)


def ensure(module, pip_name=None):
    try:
        return importlib.import_module(module)
    except ImportError:
        print(f"Installing {pip_name or module} ...")
        if run([sys.executable, "-m", "pip", "install", "--upgrade", pip_name or module]) != 0:
            sys.exit(f"Could not install {pip_name or module}. Install it manually and retry.")
        importlib.invalidate_caches()
        return importlib.import_module(module)


def build():
    ensure("platformio")
    if (ROOT / ".git").exists():
        run(["git", "-C", ROOT, "submodule", "update", "--init", "--recursive"])
    if run([sys.executable, "-m", "platformio", "run", "-e", ENV, "-d", ROOT]) != 0:
        sys.exit("Build failed - see the compiler output above.")
    if not DEFAULT_BIN.exists():
        sys.exit(f"Build finished but {DEFAULT_BIN.name} was not produced.")


def pick_port(preferred):
    if preferred:
        return preferred
    ensure("serial", "pyserial")
    ports = list(importlib.import_module("serial.tools.list_ports").comports())
    espressif = [p for p in ports if p.vid == ESPRESSIF_VID]
    cands = espressif or ports
    if not cands:
        sys.exit(
            "No serial port found. Plug the watch in with a data-capable USB cable.\n"
            "If it still doesn't appear, put it in download mode (power off, then hold the "
            "crown/boot button while plugging USB in) and run this again."
        )
    if len(cands) == 1:
        return cands[0].device
    print("Several serial ports found:")
    for i, p in enumerate(cands):
        print(f"  [{i}] {p.device}  {p.description}")
    return cands[int(input("Pick one: "))].device


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", action="store_true", help="force a fresh PlatformIO build first")
    ap.add_argument("--bin", type=Path, help="flash this merged .bin instead of the local build")
    ap.add_argument("--port", help="serial port (default: auto-detect)")
    ap.add_argument("--baud", default="921600")
    ap.add_argument("--no-flash", action="store_true", help="only build, do not flash")
    a = ap.parse_args()

    binfile = a.bin
    if binfile is None:
        if a.build or not DEFAULT_BIN.exists():
            build()
        binfile = DEFAULT_BIN
    if not binfile.exists():
        sys.exit(f"{binfile} not found.")
    if a.no_flash:
        print(f"Built: {binfile}")
        return

    ensure("esptool")
    port = pick_port(a.port)
    print(f"Flashing {binfile.name} ({binfile.stat().st_size // 1024} KB) to {port} ...")
    rc = run([sys.executable, "-m", "esptool", "--chip", "esp32s3", "--port", port, "--baud", a.baud,
              "write_flash", "0x0", binfile])
    if rc != 0:
        sys.exit("Flashing failed. Try --baud 460800, another cable/port, or download mode (see above).")
    print("\nDone. The watch reboots into Bruce; on first boot you will be asked to create a PIN.")


if __name__ == "__main__":
    main()
