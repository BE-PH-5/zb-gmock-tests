// fake_rtos: the fake clock and little event scheduler that all the fake freertos
// and esp_timer functions run on
//
// nothing ever sleeps. when the code under test blocks (vTaskDelay, or xQueueReceive /
// xSemaphoreTake with a timeout), the fake clock jumps forward and runs any events that
// come due on the way. an event is how i fake "another task or an interrupt did something
// at time t", like an ack showing up over the radio 250 ms after a send
// that way i can test timeouts and retries down to the exact microsecond, and a test that
// covers 900 ms of firmware time still finishes instantly
//
// this is a fake (a simple version that actually works), not a mock, so it doesn't check
// expectations. the mocks are in the test files
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "freertos/FreeRTOS.h"

namespace fake_rtos {

constexpr int64_t kTickUs = 1000000 / configTICK_RATE_HZ;  // 10000 us per tick
constexpr int64_t kForever = INT64_MAX;

// wipes all events, queues, semaphores and records and sets the clock
// the clock is what esp_timer_get_time() returns, the tick count is clock / kTickUs
void reset(int64_t start_us = 1000000);

int64_t now_us();

// runs fn when the fake clock gets to when_us
// events at the same time run in the order they were added
void at_us(int64_t when_us, std::function<void()> fn);
inline void after_us(int64_t delay_us, std::function<void()> fn) { at_us(now_us() + delay_us, std::move(fn)); }

// moves the clock forward and runs whatever events come due
void advance_us(int64_t delta_us);

// keeps running due events until ready() is true or the clock hits deadline_us
// the blocking fake calls are all built on this
bool wait_until(int64_t deadline_us, const std::function<bool()>& ready);

// the deadline for a blocking call that waits `ticks`
int64_t deadline_for(TickType_t ticks);

// every vTaskDelay() argument in order, so a test can check how long the code waited
const std::vector<TickType_t>& delays();

// how many recursive mutex takes are held right now, BusLock uses one
int recursive_locks_held();

// names that were passed to xTaskCreate
const std::vector<std::string>& created_tasks();

// every ESP_LOGx line already formatted, like "E camera: message"
// set ZB_TEST_LOGS=1 to also print them while the tests run
const std::vector<std::string>& logs();
bool log_contains(const std::string& text);

}  // namespace fake_rtos
