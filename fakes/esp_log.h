// fake esp_log.h
// every log line gets saved so a test can check it (fake_rtos::logs()), and it only
// prints when ZB_TEST_LOGS=1 so normal test runs stay quiet
// the format attribute makes the compiler check printf formats the same way the real
// macros do, so a bad %u still shows up as a warning here
#pragma once

#ifdef __cplusplus
extern "C" {
#endif
void fake_esp_log(char level, const char* tag, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
#ifdef __cplusplus
}
#endif

#define ESP_LOGE(tag, fmt, ...) fake_esp_log('E', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) fake_esp_log('W', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) fake_esp_log('I', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) fake_esp_log('D', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGV(tag, fmt, ...) fake_esp_log('V', tag, fmt, ##__VA_ARGS__)
