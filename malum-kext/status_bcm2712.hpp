#pragma once

#include "board_info.hpp"
#include "vc_mailbox.hpp"

namespace ravyn::status {

struct Stages {
    bool mailbox, rtc, sd, led, nvme, v3d, accelerator, display, ethernet, fan, apple_usb, usb, wifi,
        power_button;
};

bool publish(const Stages &stages) noexcept;
void update(bool temp_ok, uint32_t millic, bool throttle_ok, const board::Throttle &throttle, bool thermal,
            const fan::Sample &fan) noexcept;

} // namespace ravyn::status
