#pragma once

#include <cstdint>

namespace esp_brookesia::apps::aerials {

constexpr int64_t SECOND_US = 1000000;
constexpr int64_t SECONDS_WAKE_AFTER_US = 2000;

struct SecondsStep {
    bool draw = false;
    int64_t second = 0;
    int64_t wake_us = 0;
};

class SecondsSchedule {
public:
    void restart()
    {
        _drawn = NONE;
    }

    SecondsStep step(int64_t now_us)
    {
        SecondsStep st;
        st.second = (now_us >= 0) ? now_us / SECOND_US : -((-now_us + SECOND_US - 1) / SECOND_US);
        st.draw = (st.second != _drawn);
        if (st.draw) {
            _drawn = st.second;
        }
        st.wake_us = (st.second + 1) * SECOND_US + SECONDS_WAKE_AFTER_US;
        return st;
    }

    int64_t drawn() const
    {
        return _drawn;
    }

private:
    static constexpr int64_t NONE = INT64_MIN;
    int64_t _drawn = NONE;
};

} // namespace esp_brookesia::apps::aerials
