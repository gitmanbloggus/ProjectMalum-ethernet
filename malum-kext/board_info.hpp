#pragma once

#include <stdint.h>

namespace ravyn::board {

/* Raspberry Pi firmware wiki, Mailbox property interface. Unknown tags can be
 * ignored even on a successful call. Later formats may return a longer length. */
constexpr bool has_reply(uint32_t code, uint32_t bytes) noexcept {
    return (code & 0x80000000u) && (code & 0x7fffffffu) >= bytes;
}

/* Pi 5 firmware 1793277666 returns zero in the first word of measured
 * ARM/V3D replies. Other id/value tags still have to echo their id. */
constexpr bool id_reply(uint32_t code, uint32_t id, uint32_t echo, bool measured) noexcept {
    return has_reply(code, 8u) && (echo == id || (measured && echo == 0));
}

/* Linux drivers/rtc/rtc-rpi.c consumes word 1. Pi 5 firmware 1793277666
 * fills it but reports four bytes and returns zero in word 0. */
constexpr bool rtc_reply(uint32_t code, uint32_t reg, uint32_t echo) noexcept {
    if (code == 0x80000004u) return echo == 0;
    return id_reply(code, reg, echo, false);
}

/* GET_BOARD_SERIAL returns a little-endian u64. Preserve all 16 hex digits. */
inline bool format_serial(uint32_t lo, uint32_t hi, char (&out)[17]) noexcept {
    if (!(lo | hi)) return false;
    uint64_t serial = (static_cast<uint64_t>(hi) << 32) | lo;
    out[16] = 0;
    for (unsigned i = 16; i; --i) {
        out[i - 1] = "0123456789abcdef"[serial & 15u];
        serial >>= 4;
    }
    return true;
}

/* raspberrypi/utils vcgencmd(1), get_throttled. Bits 0..3 describe now,
 * 16..19 report history. Keep local history across firmware clears. */
struct Throttle {
    uint32_t raw;
    uint32_t sticky;

    // One transition per condition, even when both bits rise in the same poll.
    uint32_t update(uint32_t sample) noexcept {
        const uint32_t seen = (sample | (sample >> 16)) & 15u;
        const uint32_t changed = ((raw ^ sample) & 15u) | (seen & ~sticky);
        sticky |= seen;
        raw = sample;
        return changed;
    }
};

struct Reading {
    uint32_t value;
    bool published;
    constexpr bool changed(uint32_t next) const noexcept { return !published || value != next; }
};

} // namespace ravyn::board
