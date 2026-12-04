#include "engine.h"

#include <Arduino.h>
#include <string.h>

#include "uboot_host.h"
#include "log.h"
#include <mbedtls/base64.h>

namespace engine {

static constexpr uint32_t CHUNK = 16384;
static uint8_t chunk_buf[CHUNK];
Unit unit;
uint32_t last_backup_crc = 0;

// ---------------------------------------------------------------------------
// Download mode

EnterResult enter_download_mode(const EnterHooks &h, uint32_t timeout_ms, usbkey::KeyStats *ks) {
    ulog("Sending the key; switch the unit ON.");
    usbkey::KeyResult kr = usbkey::send_key(ks, timeout_ms, h.poll);
    switch (kr) {
        case usbkey::DP_HIGH_AT_START:
            ulog("D+ is high: the unit is already on.");
            return ENTER_ALREADY_ON;
        case usbkey::TIMEOUT:
            ulog("No ACK in %lu s: %lu packets, %lu false ACK, line %s.", (unsigned long)(timeout_ms / 1000),
                 (unsigned long)ks->packets, (unsigned long)ks->false_acks, ks->alive ? "alive" : "dead");
            return ENTER_TIMEOUT;
        case usbkey::CANCELLED:
            ulog("Key cancelled.");
            return ENTER_CANCELLED;
        default:
            break;
    }
    ulog("%s after %lu packets (%lu false ACK)", kr == usbkey::ANSWER_ACK ? "ACK" : "D+ up (ACK missed)",
         (unsigned long)ks->packets, (unsigned long)ks->false_acks);
    if (h.answered) h.answered(kr == usbkey::ANSWER_ACK);
    usbkey::PulseResult pr = usbkey::calibrate(h.cancel);
    if (pr.rmt_error) {
        ulog("Could not start the pulse generator.");
        return ENTER_FAILED;
    }
    if (pr.cancelled) {
        ulog("Stopped during calibration.");
        return ENTER_CANCELLED;
    }
    ulog("%lld ms of pulses, D+ %s, now %d", (long long)pr.pulse_ms,
         pr.drop_ms >= 0 ? "dropped (cal done)" : "still high", usbkey::dp());
    return ENTER_OK;
}

// ---------------------------------------------------------------------------
// Which unit

// M-Flasher's evidence (boards.rs): the SMK-37's calibration record (trimdat
// at 0xC1224, m-bootloader's TRIMCOPY at 0xFF000) decides; else the flash ID
// (FM-1 0x856014 / 0xB36014, SMK-37 0xEB6014).
static Unit identify_unit(const jl::Info &info) {
    uint8_t a[32] = {0}, b[32] = {0};
    char err[96];
    bool trimdat = jl::read(0xC1220, a, sizeof a, err, sizeof err) && memcmp(a + 4, "trimdat\0", 8) == 0;
    bool trimcopy = jl::read(0xFF000, b, sizeof b, err, sizeof err) && memcmp(b, "TRIMCOPY", 8) == 0;
    if (info.chip_key != 0x980F) return {MODEL_UNKNOWN, "unknown unit", "chip key is not 980F"};
    if (trimdat || trimcopy) return {MODEL_SMK37, "SMK-37", "its calibration record"};
    if (info.flash_id == 0xEB6014) return {MODEL_SMK37, "SMK-37", "flash ID"};
    if (info.flash_id == 0x856014 || info.flash_id == 0xB36014) return {MODEL_FM1, "FM-1", "flash ID, no SMK-37 data"};
    return {MODEL_UNKNOWN, "unknown unit", "flash ID not known"};
}

// ---------------------------------------------------------------------------
// USB host and loader

ConnectResult connect(jl::Info *info, char *err, size_t errlen) {
    usbkey::bus_float();
    if (!host::start()) {
        snprintf(err, errlen, "could not start the USB host");
        ulog("%s", err);
        return CONN_HOST_ERROR;
    }
    uint16_t vid = 0, pid = 0;
    if (!host::wait_device(12000, &vid, &pid, ulog, err, errlen)) {
        ulog("%s", err);
        if (vid) {
            ulog("Device %04X:%04X: not the download mode", vid, pid);
            return CONN_NOT_ROM;
        }
        return CONN_NO_DEVICE;
    }
    ulog("USB device %04X:%04X", vid, pid);
    if (vid != 0x4C4A || pid != 0x8057) {
        snprintf(err, errlen, "%04X:%04X is not the download mode", vid, pid);
        ulog("%s", err);
        return CONN_NOT_ROM;
    }
    if (!jl::start(info, ulog, err, errlen)) {
        ulog("%s", err);
        return CONN_LOADER_FAILED;
    }
    ulog("Loader M-Flasher %s at %08lX, %u MHz", info->loader, (unsigned long)info->loader_addr, info->mhz);
    ulog("Chip key %04X, flash ID %06lX", info->chip_key, (unsigned long)info->flash_id);
    unit = identify_unit(*info);
    ulog("Unit: %s (%s)", unit.name, unit.why);
    if (info->retries) ulog("%lu transfers retried", (unsigned long)info->retries);
    return CONN_OK;
}

bool keepalive() { return jl::ping() || host::connected(); }

// ---------------------------------------------------------------------------
// Backup, streamed over the serial port. Read-only: nothing here writes to the unit.
//
// Wire format, one text line each (the receiver tool checks every CRC):
//   FM1BACKUP,BEGIN,<size>,<chip crc32>,<flash id>,<chip key>
//   FM1BACKUP,D,<addr hex>,<crc32 of the bytes hex>,<base64>
//   FM1BACKUP,END,<crc32 of everything hex>

static constexpr uint32_t LINE = 1024;

bool backup_stream(const jl::Info &info) {
    char err[96];
    uint32_t chip_crc;
    if (!jl::crc32(0, FLASH_SIZE, &chip_crc, err, sizeof err)) {
        ulog("Chip CRC failed: %s", err);
        return false;
    }
    ulog("Chip CRC32 of the whole flash: %08lX", (unsigned long)chip_crc);

    // Pass 1: read everything and compare with the chip, before sending a byte.
    uint32_t crc = 0;
    uint32_t t0 = millis();
    for (uint32_t a = 0; a < FLASH_SIZE; a += CHUNK) {
        if (!jl::read(a, chunk_buf, CHUNK, err, sizeof err)) {
            ulog("Read failed at 0x%05lX: %s", (unsigned long)a, err);
            return false;
        }
        crc = jl::crc32_update(crc, chunk_buf, CHUNK);
    }
    ulog("Pass 1: read 1 MiB in %lu ms, CRC32 %08lX", (unsigned long)(millis() - t0), (unsigned long)crc);
    if (crc != chip_crc) {
        ulog("Pass 1 does not match the chip: nothing sent. Try again (command r, then g).");
        return false;
    }

    // Pass 2: read again and stream, checking this read against the chip too.
    Serial.printf("FM1BACKUP,BEGIN,%lu,%08lx,%06lx,%04x\n", (unsigned long)FLASH_SIZE, (unsigned long)chip_crc,
                  (unsigned long)info.flash_id, info.chip_key);
    static char b64[((LINE + 2) / 3) * 4 + 4];
    crc = 0;
    for (uint32_t a = 0; a < FLASH_SIZE; a += CHUNK) {
        if (!jl::read(a, chunk_buf, CHUNK, err, sizeof err)) {
            Serial.printf("FM1BACKUP,ABORT\n");
            ulog("Read failed at 0x%05lX: %s", (unsigned long)a, err);
            return false;
        }
        crc = jl::crc32_update(crc, chunk_buf, CHUNK);
        for (uint32_t o = 0; o < CHUNK; o += LINE) {
            size_t n = 0;
            mbedtls_base64_encode((unsigned char *)b64, sizeof b64, &n, chunk_buf + o, LINE);
            b64[n] = 0;
            uint32_t lc = jl::crc32_update(0, chunk_buf + o, LINE);
            Serial.printf("FM1BACKUP,D,%05lx,%08lx,%s\n", (unsigned long)(a + o), (unsigned long)lc, b64);
        }
    }
    Serial.printf("FM1BACKUP,END,%08lx\n", (unsigned long)crc);
    Serial.flush();
    if (crc != chip_crc) {
        ulog("Pass 2 does not match the chip: DISCARD this backup.");
        return false;
    }
    last_backup_crc = crc;
    ulog("Backup streamed; pass 2 CRC32 %08lX matches the chip.", (unsigned long)crc);
    return true;
}

}  // namespace engine
