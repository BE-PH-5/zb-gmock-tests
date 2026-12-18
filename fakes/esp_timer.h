// fake esp_timer.h, the time it returns comes from the fake clock in fake_rtos.h
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int64_t esp_timer_get_time(void);  // same signature as esp-idf v6.1.1
#ifdef __cplusplus
}
#endif
