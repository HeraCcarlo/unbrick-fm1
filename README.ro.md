# M-VAVE FM-1 — recuperare după flash întrerupt (4 decembrie 2026)

## Ce s-a întâmplat
- Unitate nouă M-VAVE FM-1 (cu logo M-VAVE). Se instala un firmware alternativ prin
  thefirmwarehub.com, de pe Mac.
- VMware Fusion a preluat dispozitivul USB în timpul flash-ului (alesesem „Windows" +
  „never ask again"). Flash-ul s-a întrerupt la jumătate.
- Rezultat: ecran negru, fără LED-uri, fără butoane aprinse. Mac-ul vedea doar `CC` pe portul
  USB-C (fără `USB2`), niciun dispozitiv. Combinațiile de butoane (OCT-/OCT+, pornit/oprit de 3 ori)
  nu au făcut nimic.
- Posibilă cauză suplimentară (neconfirmată): unitatea are cipul flash **B36014** (varianta mai
  nouă), iar unele firmware-uri custom nu sunt compatibile cu el. Comutatorul „Newer flash chip"
  din tool-urile thefirmwarehub/Adafruit ascunde firmware-urile incompatibile.

## Diagnostic
- Dump-ul flash-ului arată un loader `FELUCCA` (la 0xE004C) și o înregistrare `ota-FM-1`
  (la 0xE4F08) rămase de la instalarea custom, iar zona de aplicație 0x4000–0x92FFF plină.
  Tipar consistent cu o aplicație pe jumătate nouă, pe jumătate veche, care blochează cipul
  înainte să pornească USB-ul. Nu am comparat cu o imagine oficială.
- Fără USB nu poate ajuta software-ul obișnuit (M-Flasher, UBOOT1.00). Singura cale este să
  forțezi bootloader-ul din ROM al cipului (JieLi AC791N / WL82) trimițând secvența `USB_KEY`
  (0x16EF) pe liniile D+/D- la pornire.

## Soluția folosită
Nu aveam XIAO RP2040 / Pico, dar aveam un **Olimex ESP32-S3-DevKit-LiPo**. Pinii USB nativi
(GPIO19 = D-, GPIO20 = D+) ai ESP32-S3 pot face același lucru ca FM-1 Transporter.
Am portat nucleul proiectului `cardputer-synth-rescue` (Julius Vitkauskas, MIT) pentru placa
Olimex, fără ecran, cu consolă serială.

Cablare:
- Cablul 1: Mac -> conectorul **UART/programare** al Olimex (apare ca `/dev/cu.usbserial-*`, CH340).
- Cablul 2: conectorul **OTG** al Olimex -> FM-1 (USB-C de date).

Secvența (din `olimex-firmware/tools/fm1ctl.py`, vezi logurile din `logs/`):
1. FM-1 oprit și încărcat complet. `g` = placa trimite cheia; FM-1 se pornește ABIA atunci.
   Răspuns: `WL82 UBOOT1.00`, chip key `980F`, flash ID `B36014`.
2. `b` = backup complet 1 MiB, citit de două ori și verificat cu CRC32-ul cipului
   (`8861C5DC`). Trei backup-uri independente au fost identice.
3. `w` = planul: 4 sectoare de scris, 163 de șters. Scrierea cere să tastezi `WRITE`.
   S-a scris m-bootloader (MIT) în 0x0000–0x3FFF și s-a șters 0x4000–0xFEFFF. 0xFF000+ neatins.
   Verificat cu CRC32 pe cip.
4. `x` = unitatea a repornit și a apărut pe Mac ca **„FM-1 Update"** (mod MIDI al bootloader-ului).
5. Firmware-ul stock (V15/V16) s-a instalat apoi cu M-UPGRADE de la M-VAVE. Unitatea merge.

## Ce e în folder
- `backups/FM-1-backup-20261204.bin` — flash-ul complet de dinainte de recuperare
  (SHA-256 `034adc281f758cb6dcbafa2f23ba0959df1d342e4012ad27d7bc03dff2cfa52f`). Conține datele
  unității (nu-l da altcuiva).
- `olimex-firmware/` — codul (PlatformIO). Build: `pio run`, flash pe placă: `pio run -t upload
  --upload-port /dev/cu.usbserial-XXX`. Pin `platform` la pioarduino `55.03.312` (Arduino-ESP32 3.3.12);
  versiunea 4.x nu compilează (lipsește `io_od_mode`). Comenzi în `src/main.cpp`.
- `logs/` — ieșirea sesiunilor (fm1-go: prima conectare + primul backup; run2: plan, confirmare
  expirată, nimic scris; run3: scrierea reușită).

## Lecții
- Nu rula flasherul din VM și nu da „never ask again" la dialogul USB din VMware.
- Încarcă FM-1 complet înainte de orice flash (rulează pe baterie).
- Instalează întâi firmware-ul stock, apoi cel custom; folosește „Newer flash chip" pe unitățile
  cu logo M-VAVE.
- Ordinea contează: cheia USB_KEY trebuie să fie pe linii ÎNAINTE să pornești FM-1.
- `system_profiler SPUSBDataType` iese gol pe acest Mac; folosește `ioreg -p IOUSB -l`.

## Surse
- https://github.com/Quixotic7/MvaveFM1Unbricker (TRANSPORTER-GUIDE.md)
- https://github.com/kurogedelic/FM-1-transporter
- https://github.com/jvitkauskas/cardputer-synth-rescue
- https://github.com/OLIMEX/ESP32-S3-DevKit-LiPo
- https://thefirmwarehub.com/tools/rescue/
- https://learn.adafruit.com/fm-1-firmware-flasher
