#!/usr/bin/env python3
"""Talk to the Olimex FM-1 recovery firmware over its UART USB-C port.

  fm1ctl.py PORT cmd [cmd...]      send commands (p, g, b, x, r) one after another and
                                   print everything the board says. A backup is saved to
                                   --out (default backups/backup-<timestamp>.bin) only if
                                   every line CRC and the final CRC match the chip's.
  --wait SECONDS                   how long to listen after the last command (default 90)
Writing: the 'w' command only plans; the board then asks for the word WRITE, which this tool
asks YOU to type (it never confirms on its own). Use a long --wait (e.g. 600) for g b w.
"""
import argparse, base64, binascii, os, sys, time, zlib
import serial


def crc32(b):
    return zlib.crc32(b) & 0xFFFFFFFF


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument("cmds", nargs="*")
    ap.add_argument("--wait", type=float, default=90)
    ap.add_argument("--out")
    ap.add_argument("--until", help="stop when this text appears in the output")
    a = ap.parse_args()

    s = serial.Serial(a.port, 460800, timeout=0.2)
    # do not reset the board when opening the port
    s.dtr = False
    s.rts = False

    buf = bytearray(1 << 20)
    got = bytearray((1 << 20) // 1024)  # one flag per KiB
    chip_crc = None
    final_crc = None
    lines_ok = 0
    bad = 0
    stop = False
    line = b""
    deadline = time.time() + a.wait
    pending = list(a.cmds)
    next_send = time.time() + 3.0   # the board resets when the port opens; give it time to boot
    wait_for = None                 # text (any of) that must appear before the next command is sent
    WAITS = {"g": ("CONNECTED", "NOT reached", "Connect failed", "already"),
             "b": ("Backup streamed", "FAILED", "Refusing", "Not connected", "refusing"),
             "w": ("To WRITE", "Refusing", "refusing", "Not connected", "Planning failed")}

    saved = [False]

    def finish_backup():
        if chip_crc is None or saved[0]:
            return
        ok = (bad == 0 and all(got) and final_crc == chip_crc and crc32(bytes(buf)) == chip_crc)
        print(f"[backup check: lines ok {lines_ok}, bad {bad}, all present {all(got)}, "
              f"crc {crc32(bytes(buf)):08x} vs chip {chip_crc:08x}] -> {'VALID' if ok else 'NOT VALID'}", flush=True)
        saved[0] = True
        if ok:
            out = a.out or os.path.join("backups", time.strftime("backup-%Y%m%d-%H%M%S.bin"))
            os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
            with open(out, "wb") as f:
                f.write(buf)
            print(f"[saved {out}]", flush=True)

    while time.time() < deadline and not stop:
        if pending and time.time() >= next_send and wait_for is None:
            c = pending.pop(0)
            s.write(c.encode())
            print(f">>> sent '{c}'", flush=True)
            wait_for = WAITS.get(c)
            seen_marker = wait_for is None
            next_send = time.time() + 1.0
        data = s.read(4096)
        if not data:
            continue
        for ch in data:
            if ch == 10:
                t = line.decode("latin1").rstrip("\r")
                line = b""
                if t.startswith("FM1BACKUP,"):
                    p = t.split(",")
                    if p[1] == "BEGIN":
                        chip_crc = int(p[3], 16)
                        print(f"[backup begin: size {p[2]}, chip crc {p[3]}, flash id {p[4]}, key {p[5]}]", flush=True)
                    elif p[1] == "D":
                        addr = int(p[2], 16)
                        raw = base64.b64decode(p[4])
                        if len(raw) == 1024 and crc32(raw) == int(p[3], 16) and addr + 1024 <= len(buf):
                            buf[addr:addr + 1024] = raw
                            got[addr // 1024] = 1
                            lines_ok += 1
                            if lines_ok % 128 == 0:
                                print(f"[backup {lines_ok // 10.24:.0f}%]", flush=True)
                        else:
                            bad += 1
                    elif p[1] == "END":
                        final_crc = int(p[2], 16)
                        finish_backup()
                    elif p[1] == "ABORT":
                        print("[backup aborted by the board]")
                else:
                    print(t, flush=True)
                    if "To WRITE, type the word WRITE" in t:
                        # The board asks a human to confirm. Forward what is typed here;
                        # anything other than exactly WRITE makes the board cancel.
                        try:
                            ans = input("Type WRITE and ENTER to confirm (anything else cancels): ")
                        except EOFError:
                            ans = ""
                        s.write((ans.strip() + "\n").encode())
                    if wait_for and any(w in t for w in wait_for):
                        wait_for = None
                    if a.until and a.until in t:
                        stop = True
            else:
                line += bytes([ch])

    finish_backup()
    return 0


def _unused():
    if chip_crc is not None:
        ok = (bad == 0 and all(got) and final_crc == chip_crc and crc32(bytes(buf)) == chip_crc)
        print(f"[backup check: lines ok {lines_ok}, bad {bad}, all present {all(got)}, "
              f"crc {crc32(bytes(buf)):08x} vs chip {chip_crc:08x}] -> {'VALID' if ok else 'NOT VALID'}")
        if ok:
            out = a.out or os.path.join("backups", time.strftime("backup-%Y%m%d-%H%M%S.bin"))
            os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
            with open(out, "wb") as f:
                f.write(buf)
            print(f"[saved {out}]")
            return 0
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
