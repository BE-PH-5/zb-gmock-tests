// fake esp_psram.h, the camera tests mock this so they can try both psram and no psram
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
bool esp_psram_is_initialized(void);  // same signature as esp-idf v6.1.1
#ifdef __cplusplus
}
#endif
