# Unbrick the M-VAVE FM-1 with an ESP32-S3

> **Black screen, no LEDs, no USB device on the computer after an interrupted firmware flash?**
> You don't need a Raspberry Pi Pico or a Transporter. An **Olimex ESP32-S3-DevKit-LiPo** can force
> the FM-1's ROM bootloader, back up the flash, and install a recovery bootloader so the stock
> firmware can be flashed again.

🇷🇴 [Versiunea în română](README.ro.md) · 📖 **[Step-by-step tutorial](TUTORIAL.md)**

<p align="center">
  <b>Dead FM-1</b> → ESP32-S3 sends the <code>USB_KEY</code> → ROM bootloader answers → backup → recovery bootloader → <b>"FM-1 Update"</b> → stock firmware → <b>alive</b> ✅
</p>

---

## Does this apply to you?

You are in the right place if **all** of these are true:

- ✅ M-VAVE **FM-1** (JieLi AC791N / WL82 chip), flashed with an alternative firmware that was interrupted
- ✅ The unit is completely dead: no screen, no LEDs, no lit buttons
- ✅ The computer sees **nothing** when you plug it in (on macOS: only `CC` on the USB-C port, no `USB2`)
- ✅ Button combos (OCT-/OCT+, power cycling) do nothing

If the unit still shows up as a USB/MIDI device, use the vendor's updater (M-UPGRADE) first. You don't need this.

## What you need

| Item | Notes |
|---|---|
| **Olimex ESP32-S3-DevKit-LiPo** | [Product page](https://www.olimex.com/Products/IoT/ESP32-S3/ESP32-S3-DevKit-Lipo/open-source-hardware) · [Hardware repo](https://github.com/OLIMEX/ESP32-S3-DevKit-LiPo). Has **two** USB-C ports: UART (CH340) and native USB. Both are used. |
| 2× USB-C **data** cables | Charge-only cables won't work |
| A computer | Tested on macOS. Linux/Windows should work (serial port name differs) |
| PlatformIO | To build and flash the board firmware |
| Python 3 + `pyserial` | For the helper tool that saves the backup |
| A **fully charged** FM-1 | It runs from its battery during the procedure |

> Don't have this exact board? Any ESP32-S3 with GPIO19 (D−) and GPIO20 (D+) broken out to a USB-C
> connector should do, but only the Olimex was tested here.

## How it works (short version)

1. Without USB, no normal tool can talk to the FM-1. The only way in is the chip's **ROM bootloader**.
2. The JieLi ROM listens for a special `USB_KEY` pulse sequence (`0x16EF`) on D+/D− **at power-up**.
3. The ESP32-S3's native USB pins (GPIO19/20) are used as plain GPIOs to send that sequence.
   Once the chip answers, the ESP32-S3 acts as a **USB host**, uploads a small loader, and can read/write flash.
4. This firmware then:
   - identifies the unit (`WL82 UBOOT1.00`, flash ID, chip key),
   - makes a **verified full 1 MiB backup** (read twice, checked against the chip's own CRC32),
   - writes the **m-bootloader** into `0x0000–0x3FFF` and erases `0x4000–0xFEFFF`,
   - never touches `0xFF000+` (this holds the unit's unique `key_mac`).
5. The FM-1 reboots as **"FM-1 Update"** (MIDI), and you flash the stock firmware with M-UPGRADE.

## Quick start

```bash
git clone https://github.com/HeraCcarlo/unbrick-fm1.git
cd unbrick-fm1/olimex-firmware
pio run -t upload --upload-port /dev/cu.usbserial-XXXX   # UART USB-C port of the Olimex
python3 -m venv .venv && source .venv/bin/activate && pip install pyserial
python3 tools/fm1ctl.py /dev/cu.usbserial-XXXX g b       # key + backup (FM-1 OFF at first!)
```

**Read the [full tutorial](TUTORIAL.md) before writing anything.** The write step is guarded
(it needs a valid backup from the same session and you must type `WRITE`), but you only get one
clean run at a time with a dead device.

## Console commands

| Key | Action |
|---|---|
| `p` | Pin check (nothing plugged into OTG): expects `hi 3 lo 0` |
| `g` | Send the key; **then** switch the FM-1 on; connect and read its identity |
| `b` | Verified full-flash backup, streamed to the computer |
| `w` | Rescue install (needs `g` + `b` in the same run, then type `WRITE`) |
| `x` | Leave download mode: the unit boots into the new bootloader |
| `r` | Restart the ESP32 (needed to retry `g`) |
| `q` | Cancel a running `g` |

## Safety notes

- 🔋 **Charge the FM-1 fully** first.
- 🔐 **Never publish your backup file.** It contains your unit's unique data (`key_mac`) and the vendor's firmware. That's why `backups/` is in `.gitignore`.
- 🧭 **Order matters:** the key must already be on the lines **before** the FM-1 is switched on.
- 🖥️ **Never flash from inside a VM.** The original failure here was VMware Fusion grabbing the USB device mid-flash (with "never ask again" ticked).
- ⚠️ Use at your own risk, no warranty. See [LICENSE](LICENSE).

## Real-world result

The repo ships the logs of the successful recovery in [`logs/`](logs/):

- `fm1-go.txt`: first contact (`WL82 UBOOT1.00`, chip key `980F`, flash `B36014`) and first backup
- `fm1-run2.txt`: plan shown, confirmation timed out, **nothing written** (the guard works)
- `fm1-run3.txt`: successful write, verified; the unit then appeared as **FM-1 Update**

Backup CRC32 across independent reads was identical (`8861C5DC`). The unit boots stock firmware (V15/V16) again.

## Repository layout

```
olimex-firmware/    PlatformIO project (ESP32-S3, Arduino-ESP32 via pioarduino)
  src/              key sender, USB host, JieLi protocol, backup, guarded writer
  tools/fm1ctl.py   serial helper: drives the board and saves a *verified* backup
logs/               console output of the real recovery sessions
TUTORIAL.md         step-by-step guide
README.ro.md        original story and notes, in Romanian
```

## Build notes

- `platformio.ini` pins the platform to **pioarduino 55.03.312** (Arduino-ESP32 3.3.12). Version 4.x does not compile (`io_od_mode` missing).
- Console: UART0 at **460800** baud on the Olimex UART USB-C port.

## Credits

This project stands on other people's work. Thank you:

- **Julius Vitkauskas**: [cardputer-synth-rescue](https://github.com/jvitkauskas/cardputer-synth-rescue) and [m-bootloader](https://github.com/jvitkauskas/m-bootloader) (MIT). The core of this firmware is a port of it, and the embedded bootloader images come from it. Licenses in `olimex-firmware/`.
- [Quixotic7/MvaveFM1Unbricker](https://github.com/Quixotic7/MvaveFM1Unbricker) (Transporter guide)
- [kurogedelic/FM-1-transporter](https://github.com/kurogedelic/FM-1-transporter)
- [OLIMEX ESP32-S3-DevKit-LiPo](https://github.com/OLIMEX/ESP32-S3-DevKit-LiPo) (open-source hardware)
- [thefirmwarehub.com rescue tool](https://thefirmwarehub.com/tools/rescue/) · [Adafruit FM-1 flasher guide](https://learn.adafruit.com/fm-1-firmware-flasher)

*Not affiliated with M-VAVE, Olimex, or any firmware project. "M-VAVE" and "FM-1" are trademarks of their owners.*

## Contributing

Recovered a different unit, hit a different flash chip, or ported this to another board? Open an issue or PR. Logs from your run are very welcome (redact personal paths first).
