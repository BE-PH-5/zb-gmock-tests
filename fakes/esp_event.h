// fake esp_event.h, a stub that only exists so app_main() links
#pragma once
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
esp_err_t esp_event_loop_create_default(void);
#ifdef __cplusplus
}
#endif
