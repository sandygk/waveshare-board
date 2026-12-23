#pragma once

#include <mutex>
#include "freertos/FreeRTOS.h"

// A FreeRTOS mutex on the host, for code that only takes and gives it (the video overlay).
typedef std::recursive_timed_mutex *SemaphoreHandle_t;

inline SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return new std::recursive_timed_mutex();
}

inline void vSemaphoreDelete(SemaphoreHandle_t m)
{
    delete m;
}

inline BaseType_t xSemaphoreTake(SemaphoreHandle_t m, TickType_t wait)
{
    (void)wait;
    m->lock();
    return pdTRUE;
}

inline BaseType_t xSemaphoreGive(SemaphoreHandle_t m)
{
    m->unlock();
    return pdTRUE;
}
