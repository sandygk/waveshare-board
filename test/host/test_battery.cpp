#include <cstdio>
#include <cstring>
#include "battery_logic.hpp"

using namespace battery_logic;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_decode_status()
{
    // Battery present (bit 3), VBUS good (bit 5), charging (01 in bits 6:5), constant current (2)
    Reading r = decode(0x28, 0x22, 0x0F, 0xD2, 87);
    CHECK(r.battery_present, "battery present bit");
    CHECK(r.usb_power, "VBUS good bit");
    CHECK(r.charging, "charging bits");
    CHECK(r.charger == ChargerState::CONSTANT_CURRENT, "charger state %d", (int)r.charger);
    CHECK(r.voltage_mv == 4050, "voltage %d", r.voltage_mv);
    CHECK(r.gauge_percent == 87, "percent %d", r.gauge_percent);

    // On battery: discharging (10 in bits 6:5), no VBUS, charger stopped
    r = decode(0x08, 0x45, 0xEE, 0x74, 42);
    CHECK(r.battery_present, "battery present");
    CHECK(!r.usb_power, "no VBUS");
    CHECK(!r.charging, "discharging is not charging");
    CHECK(r.charger == ChargerState::STOPPED, "charger stopped");
    CHECK(r.voltage_mv == 3700, "high bits above bit 4 are ignored: %d", r.voltage_mv);

    // Charge done on USB: standby (00), state 4
    r = decode(0x28, 0x04, 0x10, 0x68, 100);
    CHECK(!r.charging, "standby is not charging");
    CHECK(r.charger == ChargerState::DONE, "charge done");

    // No battery: voltage and gauge are not used
    r = decode(0x20, 0x05, 0x10, 0x68, 64);
    CHECK(!r.battery_present, "no battery");
    CHECK(r.voltage_mv == 0, "voltage without battery %d", r.voltage_mv);
    CHECK(r.gauge_percent == -1, "gauge without battery %d", r.gauge_percent);

    // A gauge value over 100 is not usable
    r = decode(0x08, 0x40, 0x0F, 0x00, 0xFF);
    CHECK(r.gauge_percent == -1, "gauge 255 gives %d", r.gauge_percent);
    printf("ok   battery: status, voltage and gauge registers decode as XPowersLib reads them\n");
}

static void test_voltage_curve()
{
    CHECK(percent_from_voltage(0) == 0, "0 mV");
    CHECK(percent_from_voltage(3300) == 0, "3300 mV");
    CHECK(percent_from_voltage(3800) == 50, "3800 mV gives %d", percent_from_voltage(3800));
    CHECK(percent_from_voltage(3650) == 18, "3650 mV gives %d", percent_from_voltage(3650));
    CHECK(percent_from_voltage(4200) == 100, "4200 mV");
    CHECK(percent_from_voltage(4400) == 100, "4400 mV");
    int last = -1;
    bool rising = true;
    for (int mv = 3200; mv <= 4300; mv += 5) {
        int p = percent_from_voltage(mv);
        rising = rising && (p >= last);
        last = p;
    }
    CHECK(rising, "the curve never goes down as the voltage rises");
    printf("ok   battery: voltage curve from 3.3 V (0 %%) to 4.2 V (100 %%), never going down\n");
}

static void test_voltage_filter()
{
    VoltageFilter f;
    CHECK(f.update(3900) == 3900, "first sample taken as is");
    CHECK(f.update(3800) == 3870, "a 100 mV dip moves 30 %%: %d", 3870);
    int v = 0;
    for (int i = 0; i < 30; i++) {
        v = f.update(3800);
    }
    CHECK(v <= 3810 && v >= 3800, "settles on a steady voltage: %d", v);
    CHECK(f.update(0) == 0, "no battery resets");
    CHECK(f.update(4000) == 4000, "first sample after a reset taken as is");
    printf("ok   battery: voltage smoothing\n");
}

static void test_view()
{
    Reading r = decode(0x08, 0x45, 0x0E, 0x74, 87);
    View v = view_for(r, r.voltage_mv);
    CHECK(v.percent == 87, "fuel gauge percent wins: %d", v.percent);
    CHECK(!v.charging_icon, "on battery: level icon");
    CHECK(v.show_label, "label shows");

    r = decode(0x28, 0x22, 0x0F, 0xD2, 64);
    v = view_for(r, r.voltage_mv);
    CHECK(v.charging_icon, "charging on USB: charge icon");
    CHECK(v.percent == 64, "charging keeps the percent: %d", v.percent);

    r = decode(0x28, 0x04, 0x10, 0x68, 100);
    v = view_for(r, r.voltage_mv);
    CHECK(v.charging_icon, "full on USB still shows the charge icon");
    CHECK(v.percent == 100, "full %d", v.percent);

    r = decode(0x08, 0x45, 0x0E, 0xD8, 0xFF);
    v = view_for(r, 3800);
    CHECK(v.percent == 50, "no gauge: voltage curve on the smoothed voltage: %d", v.percent);

    r = decode(0x08, 0x45, 0x0C, 0xE4, 0);
    v = view_for(r, r.voltage_mv);
    CHECK(v.percent == 1, "0 %% shows as 1 %% like Brookesia: %d", v.percent);

    r = decode(0x20, 0x05, 0, 0, 0);
    v = view_for(r, 0);
    CHECK(!v.show_label, "no battery: no label");
    CHECK(v.charging_icon, "no battery on USB: charge icon");
    CHECK(v.percent == 100, "no battery: full icon state %d", v.percent);

    View a;
    View b;
    CHECK(a == b, "equal views");
    b.percent = 99;
    CHECK(a != b, "different percent");
    printf("ok   battery: status bar view (gauge first, charge icon on USB, no label without a battery)\n");
}

// The power off writes only the soft power off bit: the discharge, PWROK and restart bits of REG 10 stay.
static void test_power_off()
{
    using namespace battery_logic;
    CHECK(power_off_value(0x30) == 0x31, "default 0x30 -> 0x%02X, not 0x31", power_off_value(0x30));
    CHECK(power_off_value(0x3C) == 0x3D, "set bits kept: 0x%02X", power_off_value(0x3C));
    CHECK(power_off_value(0x00) == 0x01, "from 0: 0x%02X", power_off_value(0x00));
    CHECK((power_off_value(0x30) & 0x02) == 0, "the restart bit must stay clear");
    CHECK(REG_COMMON_CONFIG == 0x10 && REG_PWRON_STATUS == 0x20 && REG_ONOFF_LEVEL == 0x27, "register addresses");
    CHECK(strcmp(power_on_source_name(0x01), "the power key") == 0, "bit 0 is the power key");
    CHECK(strcmp(power_on_source_name(0x04), "USB plugged in") == 0, "bit 2 is USB");
    CHECK(strcmp(power_off_source_name(0x02), "the firmware (soft power off)") == 0, "off bit 1 is the soft off");
    CHECK(strcmp(power_off_source_name(0x01), "the power key held") == 0, "off bit 0 is the key");
    CHECK(power_on_hold_ms(0x15) == 512 && power_off_hold_ms(0x15) == 6000, "levels 0x15: %d ms on, %d ms off",
          power_on_hold_ms(0x15), power_off_hold_ms(0x15));
    printf("ok   battery: power off keeps the other bits, power on and off sources, hold times\n");
}

int main()
{
    test_decode_status();
    test_power_off();
    test_voltage_curve();
    test_voltage_filter();
    test_view();
    if (s_failures) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    printf("all battery checks passed\n");
    return 0;
}
