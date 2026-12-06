// Host-test stand-in for the FreeRTOS types/constants the pure modules touch.
#pragma once

#include <stdint.h>

typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;

#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY ((TickType_t)0xFFFFFFFFu)

// The device runs CONFIG_FREERTOS_HZ=1000, so a tick is a millisecond.
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
