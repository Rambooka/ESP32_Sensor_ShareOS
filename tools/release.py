"""Builds the firmware files for the Firmware Store app on the NAS.

    python tools/release.py                 the types the rooms of this house use
    python tools/release.py esp32s3-dht11   only the types named
    python tools/release.py --all           every type platformio.ini knows
    python tools/release.py --list          show the types and which rooms use them

One file per firmware type (chip and sensor) lands in dist/firmware/:
sensorfw-<type>-<version>.bin. These "type builds" hold no room and no
passwords, so they may be kept on the NAS; a board uses what it has in its
flash from its room build. Upload the files in the app, approve them there,
then update the sensors from the app.

The version comes from git, as for every build (see firmware_version()). A tree
with uncommitted firmware changes gives a version ending in "+": such a file is
only built with --dev, for trying something out.
"""
import argparse
import hashlib
import re
import subprocess
import sys
from pathlib import Path

from common import ROOT, TYPE_PREFIX, firmware_version, room_build, room_order, type_order
from ota import find_pio

OUT = ROOT / "dist" / "firmware"


def rooms_by_type():
    """{type: [rooms built for it]} for the rooms of platformio.ini."""
    found = {}
    for room in room_order():
        kind = room_build(room)["type"]
        if kind:
            found.setdefault(kind, []).append(room)
    return found


def mark_of(data):
    """The firmware's own description of itself, as the store reads it."""
    m = re.search(rb"SENSORFW\{([^}]{0,200})\}", data)
    return dict(part.split("=", 1) for part in m.group(1).decode().split(";") if "=" in part) if m else None


def build(pio, kind, version, out):
    env = TYPE_PREFIX + kind
    done = subprocess.run([pio, "run", "-e", env], cwd=ROOT, capture_output=True, text=True,
                          encoding="utf-8", errors="replace")
    if done.returncode != 0:
        tail = "\n".join((done.stdout + done.stderr).strip().splitlines()[-15:])
        return None, "the build failed:\n" + tail
    data = (ROOT / ".pio" / "build" / env / "firmware.bin").read_bytes()
    mark = mark_of(data)
    if not mark or mark.get("type") != kind or mark.get("version") != version or mark.get("room"):
        return None, "the built file does not say it is %s %s without a room: %r" % (kind, version, mark)
    out.mkdir(parents=True, exist_ok=True)
    path = out / ("sensorfw-%s-%s.bin" % (kind, version.replace("+", "-dev")))
    path.write_bytes(data)
    return path, hashlib.sha256(data).hexdigest()


def main():
    ap = argparse.ArgumentParser(description="Build the firmware files for the Firmware Store app.")
    ap.add_argument("types", nargs="*", help="firmware types, e.g. esp32s3-dht11 (default: the types the rooms use)")
    ap.add_argument("--all", action="store_true", help="every type of platformio.ini")
    ap.add_argument("--list", action="store_true", help="show the types and leave")
    ap.add_argument("--dev", action="store_true", help="also build from uncommitted firmware changes (version ends in +)")
    ap.add_argument("--out", default=str(OUT), help="folder for the files (default: dist/firmware)")
    args = ap.parse_args()

    known, used = type_order(), rooms_by_type()
    if args.list:
        for kind in known:
            print("%-24s %s" % (kind, ", ".join(used.get(kind, [])) or "-"))
        return 0

    wanted = known if args.all else (args.types or [k for k in known if k in used])
    unknown = [k for k in wanted if k not in known]
    if unknown:
        print("Not a firmware type of platformio.ini: %s\nKnown: %s" % (", ".join(unknown), ", ".join(known)))
        return 2
    if not wanted:
        print("No room of platformio.ini has a type that can be built.")
        return 2

    version = firmware_version()
    if version.endswith("+") and not args.dev:
        print("The firmware has uncommitted changes (version %s). Commit and tag first, or use --dev\n"
              "for a file to try out." % version)
        return 2
    pio = find_pio()
    if not pio:
        print("PlatformIO was not found (pio is not on PATH and not in ~/.platformio/penv).")
        return 2

    print("Firmware %s, %d type%s. A type built for the first time takes a few minutes." % (
        version, len(wanted), "" if len(wanted) == 1 else "s"))
    failed = 0
    for kind in wanted:       # one after the other: two builds of this project must not run together
        print("%-24s building..." % kind, flush=True)
        path, result = build(pio, kind, version, Path(args.out))
        if path is None:
            failed += 1
            print("%-24s FAILED: %s" % (kind, result))
        else:
            print("%-24s %s  (%d bytes, SHA-256 %s...)" % (kind, path.relative_to(ROOT) if path.is_relative_to(ROOT) else path,
                                                          path.stat().st_size, result[:16]))
    if not failed:
        print("\nUpload the files in the Firmware Store app on the NAS and approve them there.")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
