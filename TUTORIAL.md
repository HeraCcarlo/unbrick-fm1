# Tutorial: recover a dead M-VAVE FM-1 with an Olimex ESP32-S3

Estimated time: 30–45 minutes. Difficulty: medium. No soldering.

> ⚠️ This writes to the flash of a dead device. Read the whole tutorial once before you start.
> The write step is guarded, but you use this at your own risk.

## 0. Is the unit really "dead"?

| Symptom | Dead FM-1 (this tutorial) |
|---|---|
| Screen | black |
| LEDs / lit buttons | none |
| Computer | sees no USB/MIDI device (macOS: only `CC` on the port, no `USB2`) |
| Button combos / power cycling | nothing happens |

Typical cause: a firmware flash interrupted halfway (the USB device was grabbed by a VM, the
cable came out, the unit's battery ran out), or a custom firmware not compatible with the newer
**B36014** flash chip.

## 1. Hardware

- **Olimex ESP32-S3-DevKit-LiPo** ([product page](https://www.olimex.com/Products/IoT/ESP32-S3/ESP32-S3-DevKit-Lipo/open-source-hardware))
- 2× USB-C **data** cables
- FM-1, **fully charged**

The Olimex board has two USB-C connectors:

| Connector | Chip | Used for |
|---|---|---|
| **UART** (programming) | CH340 → shows up as `/dev/cu.usbserial-*` (macOS) | console + flashing this firmware |
| **USB / OTG** | ESP32-S3 native USB (GPIO19 = D−, GPIO20 = D+) | talks to the FM-1 |

```
 Computer ──USB-C #1──► [Olimex UART port]   (console, 460800 baud)
                         Olimex
 FM-1     ◄──USB-C #2── [Olimex OTG port]    (ESP32 acts as USB host)
```

## 2. Software setup (on the computer)

```bash
git clone https://github.com/HeraCcarlo/unbrick-fm1.git
cd unbrick-fm1/olimex-firmware
pip install platformio pyserial     # or use a venv
```

Find the serial port after plugging cable #1 into the **UART** connector:

```bash
ls /dev/cu.usbserial-*        # macOS
ls /dev/ttyUSB*               # Linux
```

> `system_profiler SPUSBDataType` came back empty on the test Mac; `ioreg -p IOUSB -l` works.

Build and flash the board firmware (the FM-1 is **not** connected yet):

```bash
pio run -t upload --upload-port /dev/cu.usbserial-XXXX
```

`platformio.ini` pins pioarduino `55.03.312`. Don't switch to 4.x, it doesn't compile.

## 3. Check the pins (optional but quick)

With **nothing** in the OTG port:

```bash
python3 tools/fm1ctl.py /dev/cu.usbserial-XXXX p --wait 10
```

Expected: `Pin check (nothing plugged in): hi 3 lo 0 (expected 3 and 0)`.
Anything else means the pins are shorted or something is plugged in.

## 4. Connect the FM-1 (but keep it OFF)

1. FM-1 **off** and fully charged.
2. Cable #2 from the Olimex **OTG** connector to the FM-1's USB-C data port.
3. Close anything that could grab USB devices. **Never run this from a VM.**

## 5. Send the key and connect (`g`)

```bash
python3 tools/fm1ctl.py /dev/cu.usbserial-XXXX g --wait 120
```

The board starts sending the `USB_KEY` and prints a counter:

```
key: 2424 packets, 0 false ACK, line alive  (switch the FM-1 ON now; q cancels)
```

**Now switch the FM-1 on.** The order matters: the key has to be on the lines *before* the unit powers up.
(If you power it first, the ROM already moved on. Turn it off and repeat.)

Success looks like this:

```
ACK after 21454 packets (0 false ACK)
INQUIRY: WL82 UBOOT1.00
Chip key 980F, flash ID B36014
CONNECTED. Unit: FM-1.
```

If it times out after 60 s: unit was on already, bad cable (charge-only?), cable in the wrong
connector, or flat battery. Send `r` (or replug the Olimex), start again.

## 6. Back up the flash (`b`), do not skip

`g` and `b` (and later `w`) must happen **in the same run**, because the board forgets the
session when it restarts. So run them together:

```bash
python3 tools/fm1ctl.py /dev/cu.usbserial-XXXX g b --wait 300
```

The tool reads the whole 1 MiB twice, checks each 1 KiB line with CRC32, and compares the result to the chip's own CRC32. It saves
the file only if everything matches:

```
Backup streamed; pass 2 CRC32 8861C5DC matches the chip.
[backup check: lines ok 1024, bad 0, all present True, crc ... vs chip ...] -> VALID
[saved backups/backup-YYYYMMDD-HHMMSS.bin]
```

If it says `NOT VALID`, do not use the file. Run it again.

> 🔐 **Keep this file private.** It contains the vendor's firmware and your unit's unique data
> (`key_mac` at `0xFF000+`). The repo's `.gitignore` already excludes `backups/` and `*.bin`.
> I made three independent backups on the real unit and all matched.

## 7. Install the recovery bootloader (`w`)

If you only ran `g b` in step 6, start fresh: switch the FM-1 **off**, unplug and replug the
Olimex UART cable (this is the same as sending `r`; the key can only be sent once per board run).
Then run the whole sequence in one go:

```bash
python3 tools/fm1ctl.py /dev/cu.usbserial-XXXX g b w --wait 600
```

(Remember to switch the FM-1 on when asked, as in step 5.)

The board refuses to write unless **all** of these hold:

- the unit is recognised as an FM-1,
- a valid backup was made in this same run,
- the flash CRC32 still equals the backup's,
- the embedded bootloader image passes its own check.

Then it scans the flash and prints the plan:

```
PLAN: 4 sectors to write, 163 to erase, in 4 runs.
This puts m-bootloader into 0x0000-0x3FFF and erases 0x4000-0xFEFFF. 0xFF000 and up is not touched.
To WRITE, type the word WRITE and ENTER within 300 s. Anything else cancels.
```

The tool asks you to type it:

```
Type WRITE and ENTER to confirm (anything else cancels):
```

Type `WRITE` + ENTER. Anything else (or waiting out the timeout) cancels and **nothing is written**.
(`logs/fm1-run2.txt` is exactly that case.)

During the write **do not touch the cables or the power**. At the end:

```
Verified: 0x00000-0x92FFF... 0xFF000- unchanged
DONE. The unit now has the recovery bootloader.
```

If it says `WRITE FAILED`: **don't power the unit off.** Restart the board with `r`, run `g b` again and keep the log. Open an issue with it.

## 8. Reboot into the new bootloader (`x`)

```bash
python3 tools/fm1ctl.py /dev/cu.usbserial-XXXX x --wait 20
```

> The `x` command only works while the board is still in the session from step 7. If you already
> restarted the board, just power-cycle the FM-1.

The unit restarts and shows up on the computer as **"FM-1 Update"** (a MIDI device).
A Python `Device not configured` error at this point is normal: the board's USB link
re-enumerates as it restarts (see the end of `logs/fm1-run3.txt`).

## 9. Flash the stock firmware

1. Unplug the Olimex from the FM-1 and connect the FM-1 directly to the computer.
2. Flash the **stock** firmware (V15/V16) with M-VAVE's **M-UPGRADE** tool.
3. The FM-1 boots normally. 🎉

Only then, if you want a custom firmware: pick one that is compatible with your flash chip. Use
the **"Newer flash chip"** switch in the thefirmwarehub / Adafruit flasher on units with the M-VAVE logo (flash ID `B36014`).

## Troubleshooting

| Problem | What to check |
|---|---|
| Counter runs but never `ACK` | Switch the FM-1 on *while* it is counting. Unit fully charged? Data cable (not charge-only)? Cable in the **OTG** port? |
| `Pin check` isn't `hi 3 lo 0` | Unplug the OTG cable, retry. Check the board isn't damaged. |
| `The key was already sent in this run` | Send `r` (restart board), then `g` again |
| `Connect failed` / `Download mode NOT reached` | `r`, power the FM-1 off, retry. Try another USB-C cable. |
| `Refusing: no valid backup in this run` | Run `g b w` together, with a valid `b` |
| Build error `io_od_mode` | Wrong platform version, keep the pioarduino `55.03.312` pin |
| Serial port busy | Close any other monitor (`screen`, `pio device monitor`) |
| Unit doesn't appear as "FM-1 Update" | Power-cycle the FM-1 with the Olimex unplugged; check `ioreg -p IOUSB -l` (macOS) or `lsusb` / `aconnect -l` (Linux) |

## Console commands

Use these if you prefer a plain serial terminal (460800 baud, send one letter + ENTER).
Note: a terminal can't save the backup file, the helper tool does the decoding and
verification.

| Key | Action |
|---|---|
| `p` | pin check |
| `g` | send key, connect |
| `b` | backup |
| `w` | rescue install (asks for `WRITE`) |
| `x` | leave download mode |
| `r` | restart the ESP32 |
| `q` | cancel `g` |

## Lessons learned

- Never flash from a VM, and don't tick "never ask again" on a USB capture dialog.
- Charge the unit fully before any flash.
- Install the **stock** firmware first, then the custom one.
- The key must be on the lines **before** the unit is powered on.
