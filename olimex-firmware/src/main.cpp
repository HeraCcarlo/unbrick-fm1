// FM-1 recovery for the Olimex ESP32-S3-DevKit-LiPo: read-only backup, and a guarded rescue install.
//
// Console: UART0 (the board's UART USB-C port) at 460800 baud.
// The OTG USB-C port (GPIO19/20) goes to the FM-1 with a USB-C data cable.
// Based on synth-rescue by Julius Vitkauskas (MIT), M-Flasher and FM-1 Transporter.
//
// Commands (one letter + ENTER):
//   p  pin check, nothing plugged into the OTG port
//   g  go: send the key, then YOU switch the FM-1 on; then connect and read its identity
//   b  backup: stream the whole 1 MiB flash to the computer (needs g first)
//   w  rescue install: m-bootloader into 0x0000-0x3FFF, erase 0x4000-0xFEFFF, 0xFF000+ untouched.
//      Needs g and a valid backup (b) in this same run, and WRITE typed at the prompt.
//   x  leave download mode (the unit boots its application)
//   r  restart this board (needed to try g again)
//   q  cancels a running g
// Nothing is written unless w is used and WRITE is typed.
#include <Arduino.h>
#include <stdarg.h>
#include <string.h>

#include "engine.h"
#include "jl.h"
#include "writer.h"
#include "log.h"
#include "usbkey.h"

void ulog(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    Serial.printf("[%8lu] %s\n", (unsigned long)millis(), buf);
}

static jl::Info info;
static bool connected = false;
static bool key_done = false;

static bool cancel_requested() {
    while (Serial.available()) {
        int c = Serial.read();
        if (c == 'q' || c == 'Q') return true;
    }
    return false;
}

static bool poll_key(const usbkey::KeyStats *s) {
    static uint32_t last = 0;
    if (millis() - last > 1000) {
        last = millis();
        ulog("key: %lu packets, %lu false ACK, line %s  (switch the FM-1 ON now; q cancels)",
             (unsigned long)s->packets, (unsigned long)s->false_acks, s->alive ? "alive" : "dead");
    }
    return cancel_requested();
}

static void on_answered(bool ack) { ulog("The unit answered the key (%s). Calibrating...", ack ? "ACK" : "D+ up"); }

static void cmd_go() {
    if (key_done) {
        ulog("The key was already sent in this run. Send r to restart the board, then g.");
        return;
    }
    ulog("Make sure the FM-1 is OFF, the cable is in the OTG port, then it will ask you to switch it ON.");
    ulog("Sending the key for up to 60 s...");
    engine::EnterHooks h = {poll_key, on_answered, cancel_requested};
    usbkey::KeyStats ks = {};
    key_done = true;  // the USB pins are ours until a restart
    engine::EnterResult r = engine::enter_download_mode(h, 60000, &ks);
    if (r != engine::ENTER_OK) {
        ulog("Download mode NOT reached (result %d). Send r, then try again.", (int)r);
        return;
    }
    char err[128];
    engine::ConnectResult cr = engine::connect(&info, err, sizeof err);
    if (cr != engine::CONN_OK) {
        ulog("Connect failed (%d): %s", (int)cr, err);
        ulog("Send r to restart the board and try again.");
        return;
    }
    connected = true;
    ulog("CONNECTED. Unit: %s. Next: b (backup, read-only).", engine::unit.name);
}

static void cmd_backup() {
    if (!connected) {
        ulog("Not connected. Use g first.");
        return;
    }
    if (engine::unit.model != engine::MODEL_FM1) {
        ulog("The unit is not recognized as an FM-1 (%s): refusing.", engine::unit.name);
        return;
    }
    if (!engine::backup_stream(info)) ulog("Backup FAILED. Do not use any file the receiver saved.");
}

static void write_progress(uint32_t done, uint32_t total) { ulog("progress %lu/%lu", (unsigned long)done, (unsigned long)total); }

static bool read_confirmation(const char *word, uint32_t timeout_ms) {
    char buf[16];
    size_t n = 0;
    uint32_t t0 = millis(), last_ping = millis();
    while (millis() - t0 < timeout_ms) {
        if (!Serial.available()) {
            if (millis() - last_ping > 2000) {  // keep the session with the unit busy while waiting
                last_ping = millis();
                if (!jl::ping()) {
                    ulog("The unit stopped answering while waiting: cancelled, nothing written.");
                    return false;
                }
            }
            delay(5);
            continue;
        }
        int c = Serial.read();
        if (c == '\r' || c == '\n') {
            if (n == 0) continue;  // a leftover newline
            buf[n] = 0;
            return strcmp(buf, word) == 0;
        }
        if (n < sizeof buf - 1) buf[n++] = (char)c;
        else return false;
    }
    return false;
}

static void cmd_write() {
    if (!connected) {
        ulog("Not connected. Use g first.");
        return;
    }
    if (engine::unit.model != engine::MODEL_FM1) {
        ulog("The unit is not recognized as an FM-1 (%s): refusing.", engine::unit.name);
        return;
    }
    if (engine::last_backup_crc == 0) {
        ulog("Refusing: no valid backup in this run. Use b first and keep the saved file.");
        return;
    }
    const writer::Image &img = writer::image(writer::FM1);
    char err[160];
    if (!writer::image_ok(img, err, sizeof err)) {
        ulog("Refusing: %s", err);
        return;
    }
    uint32_t now;
    if (!jl::crc32(0, engine::FLASH_SIZE, &now, err, sizeof err)) {
        ulog("Cannot read the flash CRC: %s", err);
        return;
    }
    if (now != engine::last_backup_crc) {
        ulog("Refusing: the flash is not what the backup says (CRC %08lX, backup %08lX). Back up again.",
             (unsigned long)now, (unsigned long)engine::last_backup_crc);
        return;
    }
    static writer::Plan plan;
    if (!writer::plan(img, &plan, write_progress, err, sizeof err)) {
        ulog("Planning failed: %s", err);
        return;
    }
    ulog("PLAN: %lu sectors to write, %lu to erase, in %lu runs.", (unsigned long)plan.to_write,
         (unsigned long)plan.to_erase, (unsigned long)plan.runs);
    ulog("This puts m-bootloader into 0x0000-0x3FFF and erases 0x4000-0xFEFFF. 0xFF000 and up is not touched.");
    ulog("Backup CRC32 %08lX is what is on the unit now.", (unsigned long)engine::last_backup_crc);
    ulog("To WRITE, type the word WRITE and ENTER within 300 s. Anything else cancels. Do not touch the cables.");
    if (!read_confirmation("WRITE", 300000)) {
        ulog("Not confirmed: nothing was written.");
        return;
    }
    ulog("Writing...");
    if (!writer::apply(img, plan, ulog, write_progress, err, sizeof err)) {
        ulog("WRITE FAILED: %s", err);
        ulog("Do NOT power the unit off. Send r, then g and b again, and tell me what it says.");
        return;
    }
    ulog("DONE. The unit now has the recovery bootloader. Send x to restart it; it should appear as FM-1 Update.");
}

static void cmd_restart_unit() {
    if (!connected) {
        ulog("Not connected.");
        return;
    }
    char err[96];
    if (jl::restart(err, sizeof err)) ulog("Unit restarted into its application.");
    else ulog("Restart failed: %s", err);
    connected = false;
}

void setup() {
    Serial.begin(460800);
    delay(1500);
    // Take the USB pins from the USB Serial/JTAG PHY right away.
    usbkey::init();
    ulog("FM-1 recovery for Olimex ESP32-S3, %s (write needs: g, b, then w and WRITE).", APP_VERSION);
    ulog("Commands: p pin check | g go | b backup | w rescue install | x leave download mode | r restart board | q cancel");
}

void loop() {
    if (!Serial.available()) {
        delay(10);
        return;
    }
    int c = Serial.read();
    switch (c) {
        case 'p': {
            int hi, lo;
            usbkey::pin_check(&hi, &lo);
            ulog("Pin check (nothing plugged in): hi %d lo %d (expected 3 and 0)", hi, lo);
            break;
        }
        case 'g': cmd_go(); break;
        case 'b': cmd_backup(); break;
        case 'w': cmd_write(); break;
        case 'x': cmd_restart_unit(); break;
        case 'r':
            ulog("Restarting the board...");
            Serial.flush();
            ESP.restart();
            break;
        case '\r':
        case '\n':
        case ' ': break;
        default: ulog("Unknown command '%c'", (char)c);
    }
}
