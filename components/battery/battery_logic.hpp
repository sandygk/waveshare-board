#pragma once

#include <cstdint>

// Pure logic for the AXP2101 battery reading: no ESP-IDF, so test/host can build it.
// Register meanings from Waveshare's XPowersLib (XPowersAXP2101.tpp and AXP2101Constants.h in the vendor
// 01_AXP2101 example).
namespace battery_logic {

constexpr uint8_t ADDRESS = 0x34;
constexpr uint8_t REG_STATUS1 = 0x00;      // bit 5: VBUS good, bit 3: battery present
constexpr uint8_t REG_STATUS2 = 0x01;      // bits 6:5: 01 charging, 10 discharging, 00 standby; bits 2:0 charger state
constexpr uint8_t REG_GAUGE_CTRL = 0x18;   // bit 3: fuel gauge on
constexpr uint8_t REG_ADC_CTRL = 0x30;     // bit 0: battery voltage measurement on
constexpr uint8_t REG_VBAT_H = 0x34;       // battery voltage in mV: low 5 bits here, then 8 bits in 0x35
constexpr uint8_t REG_PERCENT = 0xA4;      // fuel gauge percentage, 0 to 100
// Power on and off, from the AXP2101 datasheet (V1.0, sections 6.5.4 and 6.13.2) and XPowersLib's shutdown().
constexpr uint8_t REG_COMMON_CONFIG = 0x10;  // bit 0: soft power off (clears itself); the other bits stay
constexpr uint8_t REG_PWRON_STATUS = 0x20;   // what turned the chip on last (one bit per source)
constexpr uint8_t REG_PWROFF_STATUS = 0x21;  // what turned it off last (kept until the battery is removed)
constexpr uint8_t REG_PWROFF_EN = 0x22;      // bit 1: holding the power key powers off
constexpr uint8_t REG_ONOFF_LEVEL = 0x27;    // bits 3:2 the hold to power off, bits 1:0 the hold to power on

enum class ChargerState : uint8_t {
    TRICKLE = 0,
    PRE = 1,
    CONSTANT_CURRENT = 2,
    CONSTANT_VOLTAGE = 3,
    DONE = 4,
    STOPPED = 5,
};

struct Reading {
    bool battery_present = false;
    bool usb_power = false;        // VBUS good
    bool charging = false;         // the charger is putting current in
    ChargerState charger = ChargerState::STOPPED;
    int voltage_mv = 0;            // 0 without a battery
    int gauge_percent = -1;        // -1 when the fuel gauge gave nothing usable
};

// What the status bar shows.
struct View {
    int percent = 100;             // 1 to 100 (Brookesia clamps to that range too)
    bool charging_icon = false;    // the charge icon instead of a level
    bool show_label = true;        // false without a battery: there is no percentage to show
};

inline bool operator==(const View &a, const View &b)
{
    return (a.percent == b.percent) && (a.charging_icon == b.charging_icon) && (a.show_label == b.show_label);
}

inline bool operator!=(const View &a, const View &b)
{
    return !(a == b);
}

// External power for the idle rules (screen_idle's USB rule): REG_STATUS1 bit 5, VBUS good, alone. Any charger
// sets it, a wall adapter as much as the Mac; a USB data link plays no part (the AXP2101 cannot see one).
inline bool external_power(uint8_t status1)
{
    return (status1 & (1 << 5)) != 0;
}

inline Reading decode(uint8_t status1, uint8_t status2, uint8_t vbat_h, uint8_t vbat_l, uint8_t percent_reg)
{
    Reading r;
    r.battery_present = (status1 & (1 << 3)) != 0;
    r.usb_power = external_power(status1);
    r.charging = ((status2 >> 5) & 0x03) == 0x01;
    uint8_t chg = status2 & 0x07;
    r.charger = (chg <= 5) ? static_cast<ChargerState>(chg) : ChargerState::STOPPED;
    if (r.battery_present) {
        r.voltage_mv = ((vbat_h & 0x1F) << 8) | vbat_l;
        r.gauge_percent = (percent_reg <= 100) ? percent_reg : -1;
    }
    return r;
}

// A single cell Li-ion resting curve, used only when the fuel gauge gives nothing usable.
inline int percent_from_voltage(int mv)
{
    struct Point {
        int mv;
        int percent;
    };
    static constexpr Point CURVE[] = {
        {3300, 0}, {3500, 5}, {3600, 10}, {3700, 25}, {3750, 40}, {3800, 50},
        {3850, 60}, {3900, 68}, {3950, 75}, {4000, 82}, {4100, 92}, {4200, 100},
    };
    constexpr int N = sizeof(CURVE) / sizeof(CURVE[0]);
    if (mv <= CURVE[0].mv) {
        return 0;
    }
    if (mv >= CURVE[N - 1].mv) {
        return 100;
    }
    for (int i = 1; i < N; i++) {
        if (mv <= CURVE[i].mv) {
            const Point &a = CURVE[i - 1];
            const Point &b = CURVE[i];
            return a.percent + ((mv - a.mv) * (b.percent - a.percent) + (b.mv - a.mv) / 2) / (b.mv - a.mv);
        }
    }
    return 100;
}

// Smooths the battery voltage between polls, so a burst of load (Wi-Fi, a video) does not make the
// voltage fallback jump. The first sample is taken as is.
class VoltageFilter {
public:
    int update(int mv)
    {
        if (mv <= 0) {
            _primed = false;
            _mv = 0;
            return 0;
        }
        if (!_primed) {
            _mv = mv;
            _primed = true;
        } else {
            _mv += (mv - _mv) * 3 / 10;
        }
        return _mv;
    }

private:
    bool _primed = false;
    int _mv = 0;
};

// The fuel gauge's percentage when it has one, else the voltage curve on the smoothed voltage.
// On USB power the charge icon shows (charging or full); without a battery the label hides.
inline View view_for(const Reading &r, int smoothed_mv)
{
    View v;
    v.charging_icon = r.usb_power;
    if (!r.battery_present) {
        v.show_label = false;
        v.percent = 100;
        return v;
    }
    int p = (r.gauge_percent >= 0) ? r.gauge_percent : percent_from_voltage(smoothed_mv);
    if (p < 1) {
        p = 1;
    }
    if (p > 100) {
        p = 100;
    }
    v.percent = p;
    return v;
}

inline const char *charger_name(ChargerState s)
{
    switch (s) {
    case ChargerState::TRICKLE: return "trickle";
    case ChargerState::PRE: return "precharge";
    case ChargerState::CONSTANT_CURRENT: return "constant current";
    case ChargerState::CONSTANT_VOLTAGE: return "constant voltage";
    case ChargerState::DONE: return "done";
    case ChargerState::STOPPED: return "not charging";
    }
    return "?";
}

// The value for REG_COMMON_CONFIG that powers the chip off: the soft power off bit added to what the
// register holds now, so the discharge, PWROK and restart bits stay as they are. Every output turns off
// except the chip's own RTC supply; the power key (held for the power on time) turns it on again.
inline uint8_t power_off_value(uint8_t common_config)
{
    return (uint8_t)(common_config | 0x01);
}

// REG_PWRON_STATUS as words, for the log: the lowest set bit's source.
inline const char *power_on_source_name(uint8_t status)
{
    if (status & 0x01) return "the power key";
    if (status & 0x02) return "the IRQ pin";
    if (status & 0x04) return "USB plugged in";
    if (status & 0x08) return "the battery charged above 3.3 V";
    if (status & 0x10) return "a battery put in";
    if (status & 0x20) return "the EN pin";
    return "unknown";
}

// REG_PWROFF_STATUS as words, for the log.
inline const char *power_off_source_name(uint8_t status)
{
    if (status & 0x01) return "the power key held";
    if (status & 0x02) return "the firmware (soft power off)";
    if (status & 0x04) return "the EN pin";
    if (status & 0x08) return "low system voltage";
    if (status & 0x10) return "USB over voltage";
    if (status & 0x20) return "a DCDC under voltage";
    if (status & 0x40) return "a DCDC over voltage";
    if (status & 0x80) return "over temperature";
    return "none recorded";
}

// REG_ONOFF_LEVEL's hold times in ms.
inline int power_on_hold_ms(uint8_t levels)
{
    static constexpr int MS[] = {128, 512, 1000, 2000};
    return MS[levels & 0x03];
}

inline int power_off_hold_ms(uint8_t levels)
{
    static constexpr int MS[] = {4000, 6000, 8000, 10000};
    return MS[(levels >> 2) & 0x03];
}

} // namespace battery_logic
