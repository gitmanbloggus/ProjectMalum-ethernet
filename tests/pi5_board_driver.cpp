// Run one board policy case per host unittest, with checks enabled under NDEBUG.
#include "board_info.hpp"
#include "fan_control.hpp"
#include "led_bcm2712.hpp"
#include "rtc_policy.hpp"

#include <cstdio>
#include <cstring>

using namespace ravyn;

#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr);                                          \
            return false;                                                                                    \
        }                                                                                                    \
    } while (0)

static bool serial_words() {
    char value[17] = {};
    CHECK(board::format_serial(0x89abcdefu, 0x01234567u, value));
    CHECK(std::strcmp(value, "0123456789abcdef") == 0);
    CHECK(board::format_serial(1, 0, value));
    CHECK(std::strcmp(value, "0000000000000001") == 0);
    CHECK(!board::format_serial(0, 0, value));
    return true;
}

static bool tag_reply() {
    CHECK(board::has_reply(0x80000008u, 8));
    CHECK(!board::has_reply(8, 8));
    CHECK(!board::has_reply(0x80000004u, 8));
    CHECK(board::has_reply(0x8000000cu, 8));
    return true;
}

static bool measured_reply() {
    CHECK(board::id_reply(0x80000008u, 3, 0, true));
    CHECK(board::id_reply(0x80000008u, 5, 0, true));
    CHECK(board::id_reply(0x80000008u, 3, 3, true));
    CHECK(!board::id_reply(0x80000008u, 3, 5, true));
    CHECK(!board::id_reply(0x80000008u, 3, 0, false));
    CHECK(!board::id_reply(0x80000004u, 3, 0, true));
    CHECK(!board::id_reply(8, 3, 3, true));
    return true;
}

static bool throttle_transitions() {
    board::Throttle state{};
    CHECK(state.update(0) == 0);
    CHECK(state.update(0x00010001) == 1);
    CHECK(state.update(0x00010001) == 0);
    CHECK(state.update(0x00010000) == 1);
    CHECK(state.sticky == 1 && state.raw == 0x10000);
    CHECK(state.update(0) == 0 && state.sticky == 1);
    CHECK(state.update(1) == 1);
    CHECK(state.update(0) == 1);
    return true;
}

static bool throttle_history() {
    board::Throttle state{};
    CHECK(state.update(0x000a0000) == 0xa);
    CHECK(state.update(0x000a0000) == 0);
    CHECK(state.update(0x5) == 5 && state.sticky == 15);
    CHECK(state.update(0xf0005) == 0);
    CHECK(state.update(0xfff000f5) == 0);
    CHECK(state.raw == 0xfff000f5 && state.sticky == 15);
    CHECK(state.update(0xf) == 10);
    CHECK(state.update(0) == 15);
    return true;
}

static bool fan_rpm() {
    CHECK(fanctl::tach_rpm(0) == 0);
    CHECK(fanctl::tach_rpm(63) == 63);
    CHECK(fanctl::tach_rpm(0x1234) == 4660);
    CHECK(fanctl::tach_rpm(7200) == 7200);
    return true;
}

static bool fan_stall_status() {
    CHECK(!fanctl::stalled(fanctl::kFlagTempFail | fanctl::kFlagSafeguard));
    CHECK(fanctl::stalled(fanctl::kFlagStalled | fanctl::kFlagSafeguard));
    return true;
}

static bool status_cache() {
    board::Reading value{};
    CHECK(value.changed(0));
    value = {0, true};
    CHECK(!value.changed(0));
    CHECK(value.changed(1));
    value = {0xffffffffu, true};
    CHECK(!value.changed(0xffffffffu));
    CHECK(value.changed(0));
    return true;
}

static bool led_modes() {
    using led::Mode;
    CHECK(led::mode(nullptr) == Mode::Activity);
    CHECK(led::mode("activity") == Mode::Activity);
    CHECK(led::mode("off") == Mode::Off);
    CHECK(led::mode("steady") == Mode::Steady);
    CHECK(led::mode("offx") == Mode::Invalid);
    CHECK(led::mode("") == Mode::Invalid);
    return true;
}

static bool led_mux() {
    CHECK(led::is_pi5(0xd04170));
    CHECK(led::is_pi5(0xc04171));
    CHECK(!led::is_pi5(0));
    CHECK(!led::is_pi5(0x504170));
    CHECK(!led::is_pi5(0xd04181));
    CHECK(led::mux_shift(0xd04170) == 4);
    CHECK(led::mux_shift(0xd04171) == 0);
    CHECK(led::level(0xdeadbeefu, false) == (0xdeadbeefu & ~(1u << 9)));
    CHECK(led::level(0x18u, true) == 0x218u);
    CHECK(led::level(0x218u, false) == 0x18u);
    return true;
}

static bool led_pulses() {
    led::Pulse p{};
    CHECK(!p.step(0) && !p.dark && p.count == 0);
    CHECK(p.step(17) && p.dark);
    CHECK(p.step(17) && !p.dark && p.count == 1);
    CHECK(!p.step(17) && p.count == 1);
    CHECK(p.step(18) && p.dark);
    CHECK(p.step(35) && !p.dark && p.count == 2);
    CHECK(p.step(35) && p.dark);
    CHECK(p.step(35) && !p.dark && p.count == 3);
    return true;
}

static bool led_wrap() {
    led::Pulse p{};
    CHECK(p.step(0xffffffffu));
    CHECK(p.step(0) && !p.dark);
    CHECK(p.step(0) && p.dark);
    CHECK(p.step(0) && !p.dark && p.count == 2);
    CHECK(!p.step(0));
    return true;
}

static bool rtc_reply() {
    CHECK(board::rtc_reply(0x80000004u, 0, 0));
    CHECK(board::rtc_reply(0x80000004u, 5, 0));
    CHECK(board::rtc_reply(0x80000004u, 7, 0));
    CHECK(!board::rtc_reply(0x80000004u, 5, 7));
    CHECK(!board::rtc_reply(0x80000000u, 0, 0));
    CHECK(!board::rtc_reply(4, 5, 0));
    CHECK(board::rtc_reply(0x80000008u, 5, 5));
    CHECK(!board::rtc_reply(0x80000008u, 5, 7));
    return true;
}

static bool charge_opt_in() {
    using rtc::Charge;
    CHECK(rtc::charge_request(nullptr).mode == Charge::Absent);
    CHECK(rtc::charge_request("").mode == Charge::Absent);
    CHECK(rtc::charge_request("xmalum_rtc_charge=max malum_rtc_charge_other=3000000").mode == Charge::Absent);
    CHECK(rtc::charge_request("malum_rtc_charge").mode == Charge::Invalid);
    CHECK(rtc::charge_request("malum_rtc_charge=").mode == Charge::Invalid);
    CHECK(rtc::charge_request(" malum_rtc_charge=0").mode == Charge::Invalid);
    CHECK(rtc::charge_request("malum_rtc_charge=3000000 malum_rtc_charge=max").mode == Charge::Invalid);
    auto value = rtc::charge_request("a=13\tmalum_rtc_charge=3000000 x=y");
    CHECK(value.mode == Charge::Voltage && value.uv == 3000000);
    CHECK(rtc::charge_request("malum_rtc_charge=max\t").mode == Charge::Max);
    return true;
}

static bool charge_invalid() {
    using rtc::Charge;
    CHECK(rtc::charge_request("malum_rtc_charge=+1").mode == Charge::Invalid);
    CHECK(rtc::charge_request("malum_rtc_charge=-1").mode == Charge::Invalid);
    CHECK(rtc::charge_request("malum_rtc_charge=3000000uV").mode == Charge::Invalid);
    CHECK(rtc::charge_request("malum_rtc_charge=3M").mode == Charge::Invalid);
    CHECK(rtc::charge_request("malum_rtc_charge=maximum").mode == Charge::Invalid);
    CHECK(rtc::charge_request("malum_rtc_charge=4294967295").uv == 4294967295u);
    CHECK(rtc::charge_request("malum_rtc_charge=4294967296").mode == Charge::Invalid);
    CHECK(rtc::charge_request("malum_rtc_charge=123456789012345678901").mode == Charge::Invalid);
    return true;
}

static bool charge_clamp() {
    CHECK(rtc::charge_request("malum_rtc_charge=1").clamp(1600000, 3500000) == 1600000);
    CHECK(rtc::charge_request("malum_rtc_charge=1777000").clamp(1600000, 3500000) == 1777000);
    CHECK(rtc::charge_request("malum_rtc_charge=3690000").clamp(1600000, 3500000) == 3500000);
    CHECK(rtc::charge_request("malum_rtc_charge=max").clamp(1600000, 3500000) == 3500000);
    CHECK(rtc::charge_request("malum_rtc_charge=2000000").clamp(1600000, 1600000) == 1600000);
    return true;
}

static bool charge_no_write() {
    CHECK(rtc::charge_request("").clamp(100, 200) == 0);
    CHECK(rtc::charge_request("malum_rtc_charge=oops").clamp(100, 200) == 0);
    const auto req = rtc::charge_request("malum_rtc_charge=max");
    CHECK(req.clamp(0, 3000000) == 0);
    CHECK(req.clamp(3000000, 0) == 0);
    CHECK(req.clamp(3100000, 3000000) == 0);
    return true;
}

static bool battery_low() {
    using rtc::Battery;
    CHECK(rtc::battery_state(true, 0, 1300000, true) == Battery::Low);
    CHECK(rtc::battery_state(true, 1299999, 1300000, true) == Battery::Low);
    CHECK(rtc::battery_state(true, 1300000, 1300000, true) == Battery::Good);
    CHECK(rtc::battery_state(true, 2900000, 1300000, true) == Battery::Good);
    CHECK(rtc::battery_state(false, 2900000, 1300000, true) == Battery::Low);
    return true;
}

static bool battery_unread() {
    using rtc::Battery;
    CHECK(rtc::battery_state(true, 0, 1300000, false) == Battery::Unknown);
    CHECK(rtc::battery_state(true, 2800000, 0, true) == Battery::Unknown);
    CHECK(rtc::battery_state(false, 0, 0, false) == Battery::Low);
    return true;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    if (!std::strcmp(argv[1], "serial_words")) return serial_words() ? 0 : 1;
    if (!std::strcmp(argv[1], "tag_reply")) return tag_reply() ? 0 : 1;
    if (!std::strcmp(argv[1], "measured_reply")) return measured_reply() ? 0 : 1;
    if (!std::strcmp(argv[1], "throttle_transitions")) return throttle_transitions() ? 0 : 1;
    if (!std::strcmp(argv[1], "throttle_history")) return throttle_history() ? 0 : 1;
    if (!std::strcmp(argv[1], "fan_rpm")) return fan_rpm() ? 0 : 1;
    if (!std::strcmp(argv[1], "fan_stall_status")) return fan_stall_status() ? 0 : 1;
    if (!std::strcmp(argv[1], "status_cache")) return status_cache() ? 0 : 1;
    if (!std::strcmp(argv[1], "led_modes")) return led_modes() ? 0 : 1;
    if (!std::strcmp(argv[1], "led_mux")) return led_mux() ? 0 : 1;
    if (!std::strcmp(argv[1], "led_pulses")) return led_pulses() ? 0 : 1;
    if (!std::strcmp(argv[1], "led_wrap")) return led_wrap() ? 0 : 1;
    if (!std::strcmp(argv[1], "rtc_reply")) return rtc_reply() ? 0 : 1;
    if (!std::strcmp(argv[1], "charge_opt_in")) return charge_opt_in() ? 0 : 1;
    if (!std::strcmp(argv[1], "charge_invalid")) return charge_invalid() ? 0 : 1;
    if (!std::strcmp(argv[1], "charge_clamp")) return charge_clamp() ? 0 : 1;
    if (!std::strcmp(argv[1], "charge_no_write")) return charge_no_write() ? 0 : 1;
    if (!std::strcmp(argv[1], "battery_low")) return battery_low() ? 0 : 1;
    if (!std::strcmp(argv[1], "battery_unread")) return battery_unread() ? 0 : 1;
    return 2;
}
