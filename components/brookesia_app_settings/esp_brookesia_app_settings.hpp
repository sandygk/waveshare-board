/*
 * SPDX-FileCopyrightText: 2023-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from Waveshare's ESP32-S3-Touch-AMOLED-2.06 examples/factory/components/Settings (commit 3de8684).
 * See NOTICE for what changed.
 */
#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"

namespace esp_brookesia::apps {

// Settings: Wi-Fi (status, scan, connect, saved networks) and About (firmware, chip, memory).
// The brightness is in the control panel.
class Settings: public systems::phone::App {
public:
    static Settings *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~Settings();

    bool closeFromUi(void);

protected:
    Settings(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static Settings *_instance;
};

} // namespace esp_brookesia::apps
