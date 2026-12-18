// the fake clock, the scheduler, and the fake freertos / esp_timer / ESP_LOGx calls
// the host tests run on, fake_rtos.h explains the idea

#include "fake_rtos.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>

#include "Wire.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

struct FakeSem {
  bool recursive = false;
  int count = 0;  // binary semaphore, 0 or 1
  int depth = 0;  // recursive mutex, how many takes are being held
};

struct FakeQueue {
  size_t length = 0;
  size_t item_size = 0;
  std::deque<std::vector<uint8_t>> items;
};

struct FakeTask {
  std::string name;
};

TwoWire Wire;

namespace {

struct Event {
  int64_t when;
  uint64_t order;
  std::function<void()> fn;
};

struct State {
  int64_t now = 0;
  uint64_t next_order = 0;
  std::vector<Event> events;
  std::vector<std::unique_ptr<FakeSem>> sems;
  std::vector<std::unique_ptr<FakeQueue>> queues;
  std::vector<std::unique_ptr<FakeTask>> tasks;
  std::vector<std::string> task_names;
  std::vector<TickType_t> delays;
  std::vector<std::string> logs;
};

State& st() {
  static State s;
  return s;
}

// index of the earliest event, or -1 if there aren't any
int earliest() {
  const auto& ev = st().events;
  int best = -1;
  for (size_t i = 0; i < ev.size(); i++) {
    if (best < 0 || ev[i].when < ev[best].when ||
        (ev[i].when == ev[best].when && ev[i].order < ev[best].order)) {
      best = int(i);
    }
  }
  return best;
}

}  // namespace

namespace fake_rtos {

void reset(int64_t start_us) {
  st() = State{};
  st().now = start_us;
}

int64_t now_us() { return st().now; }

void at_us(int64_t when_us, std::function<void()> fn) {
  st().events.push_back(Event{when_us, st().next_order++, std::move(fn)});
}

bool wait_until(int64_t deadline_us, const std::function<bool()>& ready) {
  for (;;) {
    if (ready()) return true;
    const int i = earliest();
    if (i >= 0 && st().events[i].when <= deadline_us) {
      Event e = std::move(st().events[i]);
      st().events.erase(st().events.begin() + i);
      if (e.when > st().now) st().now = e.when;
      e.fn();  // this can schedule more events or make ready() true
      continue;
    }
    if (deadline_us == kForever) {
      // on the chip this task would sleep until another task woke it up, but here
      // nothing else is ever going to run, so i report it instead of hanging forever
      std::fprintf(stderr, "fake_rtos: blocked forever with no events left\n");
      return false;
    }
    if (deadline_us > st().now) st().now = deadline_us;
    return false;
  }
}

void advance_us(int64_t delta_us) {
  wait_until(st().now + delta_us, [] { return false; });
}

int64_t deadline_for(TickType_t ticks) {
  if (ticks == portMAX_DELAY) return kForever;
  return st().now + int64_t(ticks) * kTickUs;
}

const std::vector<TickType_t>& delays() { return st().delays; }

int recursive_locks_held() {
  int total = 0;
  for (const auto& s : st().sems) total += s->depth;
  return total;
}

const std::vector<std::string>& created_tasks() { return st().task_names; }

const std::vector<std::string>& logs() { return st().logs; }

bool log_contains(const std::string& text) {
  for (const auto& line : st().logs) {
    if (line.find(text) != std::string::npos) return true;
  }
  return false;
}

}  // namespace fake_rtos

using fake_rtos::deadline_for;
using fake_rtos::wait_until;

extern "C" {

// ---- esp_timer, esp_err, esp_log ----
int64_t esp_timer_get_time(void) { return st().now; }

const char* esp_err_to_name(esp_err_t code) {
  switch (code) {
    case ESP_OK: return "ESP_OK";
    case ESP_FAIL: return "ESP_FAIL";
    case ESP_ERR_NO_MEM: return "ESP_ERR_NO_MEM";
    case ESP_ERR_NOT_SUPPORTED: return "ESP_ERR_NOT_SUPPORTED";
    case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
    default: return "UNKNOWN ERROR";
  }
}

void fake_esp_log(char level, const char* tag, const char* fmt, ...) {
  char msg[512];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  std::string line = std::string(1, level) + " " + tag + ": " + msg;
  const char* show = std::getenv("ZB_TEST_LOGS");
  if (show && std::strcmp(show, "1") == 0) std::fprintf(stderr, "[t=%lld us] %s\n", (long long)st().now, line.c_str());
  // "stdout" prints on the same stream as the firmware's printf, so logs and printed photos
  // stay in the right order (the trace comparison needs that)
  if (show && std::strcmp(show, "stdout") == 0) std::printf("[t=%lld us] log %s\n", (long long)st().now, line.c_str());
  st().logs.push_back(std::move(line));
}

// ---- tasks ----
void vTaskDelay(TickType_t ticks) {
  st().delays.push_back(ticks);
  fake_rtos::advance_us(int64_t(ticks) * fake_rtos::kTickUs);
}

TickType_t xTaskGetTickCount(void) {
  // 32 bit like the chip so it wraps at the same point
  return TickType_t(uint64_t(st().now / fake_rtos::kTickUs) & 0xffffffffu);
}

BaseType_t xTaskCreate(TaskFunction_t, const char* name, uint32_t, void*, UBaseType_t, TaskHandle_t* out) {
  st().tasks.push_back(std::make_unique<FakeTask>(FakeTask{name ? name : ""}));
  st().task_names.push_back(name ? name : "");
  if (out) *out = st().tasks.back().get();
  return pdPASS;
}

// ---- semaphores ----
SemaphoreHandle_t xSemaphoreCreateBinary(void) {
  st().sems.push_back(std::make_unique<FakeSem>());
  return st().sems.back().get();
}

SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void) {
  auto s = std::make_unique<FakeSem>();
  s->recursive = true;
  st().sems.push_back(std::move(s));
  return st().sems.back().get();
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks) {
  if (!s) {
    std::fprintf(stderr, "fake_rtos: xSemaphoreTake on a NULL semaphore\n");
    std::abort();  // a real esp32 would crash here too
  }
  if (!wait_until(deadline_for(ticks), [s] { return s->count > 0; })) return pdFALSE;
  s->count--;
  return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s) {
  if (!s || s->count >= 1) return pdFALSE;
  s->count++;
  return pdTRUE;
}

// there's only one thread, so a recursive take always works
// i still track the depth so a test can check a lock is held (fake_rtos::recursive_locks_held())
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t) {
  if (!s) {
    std::fprintf(stderr, "fake_rtos: xSemaphoreTakeRecursive on a NULL mutex\n");
    std::abort();
  }
  s->depth++;
  return pdTRUE;
}

BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s) {
  if (!s || s->depth == 0) return pdFALSE;
  s->depth--;
  return pdTRUE;
}

void vSemaphoreDelete(SemaphoreHandle_t) {}

// ---- queues ----
QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size) {
  auto q = std::make_unique<FakeQueue>();
  q->length = length;
  q->item_size = item_size;
  st().queues.push_back(std::move(q));
  return st().queues.back().get();
}

BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t ticks) {
  if (!wait_until(deadline_for(ticks), [q] { return q->items.size() < q->length; })) return errQUEUE_FULL;
  const auto* p = static_cast<const uint8_t*>(item);
  q->items.emplace_back(p, p + q->item_size);
  return pdPASS;
}

BaseType_t xQueueReceive(QueueHandle_t q, void* out, TickType_t ticks) {
  if (!wait_until(deadline_for(ticks), [q] { return !q->items.empty(); })) return pdFALSE;
  std::memcpy(out, q->items.front().data(), q->item_size);
  q->items.pop_front();
  return pdTRUE;
}

BaseType_t xQueueReset(QueueHandle_t q) {
  q->items.clear();
  return pdPASS;
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) { return UBaseType_t(q->items.size()); }

// ---- stubs app_main() needs to link, the tests never call app_main() ----
esp_err_t nvs_flash_init(void) { return ESP_OK; }
esp_err_t nvs_flash_erase(void) { return ESP_OK; }
esp_err_t esp_netif_init(void) { return ESP_OK; }
esp_err_t esp_event_loop_create_default(void) { return ESP_OK; }

}  // extern "C"
