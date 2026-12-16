#pragma once

#include <stdint.h>

namespace ravyn::rtc {

enum class Charge { Absent, Invalid, Voltage, Max };

struct ChargeRequest {
    Charge mode;
    uint32_t uv;

    /* Zero means no register write. Both limits must come from firmware. */
    constexpr uint32_t clamp(uint32_t min_uv, uint32_t max_uv) const noexcept {
        if (!min_uv || min_uv > max_uv) return 0;
        if (mode == Charge::Max) return max_uv;
        if (mode != Charge::Voltage || !uv) return 0;
        if (uv < min_uv) return min_uv;
        return uv > max_uv ? max_uv : uv;
    }
};

/* PE_parse_boot_argn coerces bare options to 1 and accepts numeric suffixes.
 * Require one literal assignment in the NUL-terminated PE_boot_args string. */
inline ChargeRequest charge_request(const char *args) noexcept {
    constexpr char name[] = "malum_rtc_charge";
    constexpr ChargeRequest invalid{Charge::Invalid, 0};
    ChargeRequest request{Charge::Absent, 0};
    while (args && *args) {
        if (*args == ' ' || *args == '\t') {
            ++args;
            continue;
        }
        const char *p = args;
        while (*args && *args != ' ' && *args != '\t')
            ++args;
        unsigned i = 0;
        while (name[i] && p != args && *p == name[i]) {
            ++p;
            ++i;
        }
        if (name[i] || (p != args && *p != '=')) continue;
        if (p == args || request.mode != Charge::Absent) return invalid;
        ++p;
        if (args - p == 3 && p[0] == 'm' && p[1] == 'a' && p[2] == 'x') {
            request.mode = Charge::Max;
            continue;
        }
        uint32_t uv = 0;
        for (; p != args; ++p) {
            if (*p < '0' || *p > '9') return invalid;
            const uint32_t digit = *p - '0';
            if (uv > (UINT32_MAX - digit) / 10u) return invalid;
            uv = uv * 10u + digit;
        }
        if (!uv) return invalid;
        request = {Charge::Voltage, uv};
    }
    return request;
}

enum class Battery { Unknown, Low, Good };

constexpr Battery battery_state(bool plausible, uint32_t uv, uint32_t min_uv, bool voltage_ok) noexcept {
    if (!plausible) return Battery::Low;
    if (!voltage_ok || !min_uv) return Battery::Unknown;
    return uv < min_uv ? Battery::Low : Battery::Good;
}

} // namespace ravyn::rtc
