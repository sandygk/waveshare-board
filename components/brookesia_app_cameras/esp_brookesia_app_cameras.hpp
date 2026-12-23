#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"

namespace esp_brookesia::apps {

// Cameras: one Lorex NVR camera full screen as live MJPEG video, with the camera's name bottom left. Each
// camera opens filled; a slider on the right edge zooms from the whole picture to 3x (it shows on a touch),
// one finger pans elsewhere, a double tap or Middle goes back to filled. First and Last are the previous and
// next camera in the board's camera order (board.local; no hidden channel), skipping offline ones. Numbers logged every 5 s ("Cams").
class Cameras: public systems::phone::App {
public:
    static Cameras *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~Cameras();

protected:
    Cameras(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static Cameras *_instance;
};

} // namespace esp_brookesia::apps
