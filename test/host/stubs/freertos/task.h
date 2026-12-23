#pragma once

#include <thread>
#include "freertos/FreeRTOS.h"

typedef void (*TaskFunction_t)(void *);
typedef void *TaskHandle_t;

inline BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                              TaskHandle_t *handle)
{
    (void)name;
    (void)stack;
    (void)prio;
    (void)handle;
    std::thread(fn, arg).detach();
    return pdPASS;
}
