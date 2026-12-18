// fake freertos/task.h
// time is fake here (see fake_rtos.h), so vTaskDelay moves the fake clock forward
// instead of actually sleeping
#pragma once

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FakeTask* TaskHandle_t;
typedef void (*TaskFunction_t)(void*);

void vTaskDelay(TickType_t ticks);
TickType_t xTaskGetTickCount(void);

// only records the task, it never runs it, the tests call task functions directly
BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t stack_depth, void* param,
                       UBaseType_t priority, TaskHandle_t* out_handle);

#ifdef __cplusplus
}
#endif
