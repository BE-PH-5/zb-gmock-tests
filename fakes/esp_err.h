// fake esp_err.h, the error codes are copied from esp-idf v6.1.1
// (components/esp_common/include/esp_err.h and nvs_flash/include/nvs.h) so the
// numbers in test output match what the real chip prints
#pragma once

#include <stdint.h>
#include <stdlib.h>

typedef int esp_err_t;

#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_INVALID_CRC 0x109
#define ESP_ERR_INVALID_VERSION 0x10A

#define ESP_ERR_NVS_BASE 0x1100
#define ESP_ERR_NVS_NO_FREE_PAGES (ESP_ERR_NVS_BASE + 0x0d)
#define ESP_ERR_NVS_NEW_VERSION_FOUND (ESP_ERR_NVS_BASE + 0x10)

#ifdef __cplusplus
extern "C" {
#endif
const char* esp_err_to_name(esp_err_t code);
#ifdef __cplusplus
}
#endif

// the real macro prints the error before it aborts, this one just aborts since
// the tests never call app_main()
#define ESP_ERROR_CHECK(x)          \
  do {                              \
    esp_err_t err_rc_ = (x);        \
    if (err_rc_ != ESP_OK) abort(); \
  } while (0)
