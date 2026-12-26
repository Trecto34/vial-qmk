#!/usr/bin/env python3
"""Watch for a left-half reflash on the direct USB port, then write the active Vial layout.

Active layout: KEYBOARD in ~/.config/hypr/config/variables.lua, set by ~/.local/bin/silakka-layout
(which also imports this file, so keep the file name).
Modes:
  (no args)  wait for the direct Silakka54 to disconnect (flash) and reconnect, then write the layout once
  --now      write the layout to the direct Silakka54 immediately
Never uses the 3-3.1 KVM port.
"""
import glob
import json
import os
import re
import select
import struct
import sys
import time

P = "/home/trecto/Projects/silakka54-firmware/"
LAYOUTS = {"lontra": P + "vial-raw-lontra.json", "capivara": P + "vial-raw-capivara.json", "colemak": P + "vial-raw-colemak-2026-12-22.json", "enthium": P + "vial-raw-enthium-pt.json"}
VARS = "/home/trecto/.config/hypr/config/variables.lua"


def active_layout():
    return re.search(r'(?m)^KEYBOARD\s*=\s*"(\w+)"', open(VARS).read())[1]


def find_direct_vial_hidraw():
    """Return (dev_path, sysfs_realpath) for the direct-connected Silakka54 Vial raw HID."""
    candidates = []
    for p in sorted(glob.glob("/sys/class/hidraw/hidraw*")):
        try:
            uev = open(f"{p}/device/uevent").read()
            if "1212" not in uev or "FEED" not in uev.upper():
                continue
            desc = open(f"{p}/device/report_descriptor", "rb").read()
            if b"\x06\x60\xff" not in desc:
                continue
            real = os.path.realpath(f"{p}/device")
            dev = f"/dev/{os.path.basename(p)}"
            candidates.append((dev, real))
        except OSError:
            continue
    direct = [c for c in candidates if "3-3.1" not in c[1]]
    return direct[-1] if direct else (None, None)


def open_and_xfer(dev):
    fd = os.open(dev, os.O_RDWR)
    while select.select([fd], [], [], 0.05)[0]:
        os.read(fd, 64)

    def xfer(payload):
        os.write(fd, b"\x00" + payload.ljust(32, b"\x00"))
        r, _, _ = select.select([fd], [], [], 2.0)
        if not r:
            raise TimeoutError(f"timeout on {payload[:4].hex()}")
        return os.read(fd, 32)

    return fd, xfer


def apply_layout(dev):
    name = active_layout()
    dump = json.load(open(LAYOUTS[name]))
    fd, xfer = open_and_xfer(dev)
    try:
        print(f"Writing {name} layout to {dev}...", flush=True)

        km_bytes = bytearray()
        for layer in dump["layout_raw"]:
            for row in layer:
                for kc in row:
                    km_bytes.extend(struct.pack(">H", kc))
        offset = 0
        while offset < len(km_bytes):
            chunk = bytes(km_bytes[offset : offset + 28])
            xfer(struct.pack(">BHB", 0x13, offset, len(chunk)) + chunk)
            offset += len(chunk)

        macro_bytes = bytes.fromhex(dump["macro_buffer_hex"])
        offset = 0
        while offset < len(macro_bytes):
            chunk = macro_bytes[offset : offset + 28]
            if any(chunk) or offset < 64:
                xfer(struct.pack(">BHB", 0x0F, offset, len(chunk)) + chunk)
            offset += len(chunk)

        for i, td in enumerate(dump["tap_dance_raw"]):
            if any(td[:4]) or td[4] != 200:
                xfer(struct.pack("<BBBBHHHHH", 0xFE, 0x0D, 0x02, i, *td))

        for i, cb in enumerate(dump["combo_raw"]):
            # Write empty slots too: only Enthium has combos
            xfer(struct.pack("<BBBBHHHHH", 0xFE, 0x0D, 0x04, i, *cb))

        for i, ko in enumerate(dump["key_override_raw"]):
            # Write empty slots too: the layouts use a different number of overrides
            xfer(struct.pack(
                "<BBBBHHHBBBB", 0xFE, 0x0D, 0x06, i,
                ko["trigger"], ko["replacement"], ko["layers"],
                ko["trigger_mods"], ko["negative_mod_mask"], ko["suppressed_mods"], ko["options"],
            ))

        for i, ar in enumerate(dump["alt_repeat_raw"]):
            if ar["keycode"] or ar["alt_keycode"]:
                xfer(struct.pack(
                    "<BBBBHHBB", 0xFE, 0x0D, 0x08, i,
                    ar["keycode"], ar["alt_keycode"], ar["allowed_mods"], ar["options"],
                ))

        for qsid_s, val_hex in dump["settings_raw"].items():
            xfer(struct.pack("<BBH", 0xFE, 0x0B, int(qsid_s)) + bytes.fromhex(val_hex)[:28])

        def get_kc(layer, row, col):
            resp = xfer(struct.pack(">BBBB", 0x04, layer, row, col))
            return struct.unpack(">H", resp[4:6])[0]

        bad = sum(get_kc(l, r, c) != kc for l, layer in enumerate(dump["layout_raw"])
                  for r, row in enumerate(layer) for c, kc in enumerate(row))
        bad += sum(xfer(bytes([0xFE, 0x0D, 0x03, i]))[1:11] != struct.pack("<5H", *cb)
                   for i, cb in enumerate(dump["combo_raw"]))
        ok = bad == 0
        print(f"{'VERIFIED' if ok else 'MISMATCH'} {name} on {dev}: {bad} wrong keys or combos", flush=True)
        return ok
    finally:
        os.close(fd)


def main():
    if "--now" in sys.argv:
        dev, _ = find_direct_vial_hidraw()
        if not dev:
            print("No direct Silakka54 found.", flush=True)
            sys.exit(1)
        apply_layout(dev)
        return

    dev, real = find_direct_vial_hidraw()
    print(f"Watching for left-half reflash (direct device now: {dev})...", flush=True)

    saw_gone = False
    while True:
        dev, real = find_direct_vial_hidraw()
        if real is None:
            if not saw_gone:
                print("Silakka54 disconnected (flashing / bootloader)...", flush=True)
                saw_gone = True
        elif saw_gone:
            print(f"Silakka54 reconnected at {dev}. Waiting 1.5 s to settle...", flush=True)
            time.sleep(1.5)
            try:
                if apply_layout(dev):
                    print("Done. Layout applied after reflash.", flush=True)
                    return
                print("Verify failed; still watching.", flush=True)
            except (OSError, TimeoutError) as e:
                print(f"Transient error ({e}); still watching.", flush=True)
            saw_gone = False
        time.sleep(0.25)


if __name__ == "__main__":
    main()
