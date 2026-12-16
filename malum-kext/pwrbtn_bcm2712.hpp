#pragma once
/* Raspberry Pi 5 power button -> HID Consumer Control Power key (BCM2712 gio bank 0 pin 20). */

namespace ravyn::pwrbtn {

bool register_power_button() noexcept;

} // namespace ravyn::pwrbtn
