// fake version of esp-idf's freertos/FreeRTOS.h so the firmware compiles on a laptop
// it only has the parts the code under test uses
// i kept the types the same as the esp32 port (32 bit ticks) so tick math wraps at the
// same point it would on the real chip
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef uint32_t TickType_t;     // esp32 port uses 32 bit ticks (configUSE_16_BIT_TICKS = 0)
typedef int BaseType_t;          // esp32 port defines portBASE_TYPE as int
typedef unsigned int UBaseType_t;

#define pdTRUE ((BaseType_t)1)
#define pdFALSE ((BaseType_t)0)
#define pdPASS pdTRUE
#define pdFAIL pdFALSE
#define errQUEUE_FULL ((BaseType_t)0)

// esp-idf defaults CONFIG_FREERTOS_HZ to 100 and the camera sdkconfig keeps it,
// so 1 tick is 10 ms here too
#define configTICK_RATE_HZ 100
#define portTICK_PERIOD_MS (1000 / configTICK_RATE_HZ)
#define portMAX_DELAY ((TickType_t)0xffffffffUL)
// copied from esp-idf v6.1.1 projdefs.h, including the 32 bit multiply, so it overflows
// the same way the real macro would
#define pdMS_TO_TICKS(xTimeInMs) \
  ((TickType_t)(((TickType_t)(xTimeInMs) * (TickType_t)configTICK_RATE_HZ) / (TickType_t)1000U))

// the tests run on one thread, so a critical section has nothing to protect
typedef struct {
  uint32_t owner;
  uint32_t count;
} portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED {0, 0}
#define portENTER_CRITICAL(mux) ((void)(mux))
#define portEXIT_CRITICAL(mux) ((void)(mux))
