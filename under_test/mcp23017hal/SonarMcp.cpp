#include "SonarMcp.h"

#include "esp_timer.h"

namespace {
constexpr float kUsPerCm = 58.0f;  // HC-SR04 datasheet: us / 58 = cm
}

bool SonarMcp::begin() {
  if (!mcp_.digitalWrite(trig_, false)) return false;
  if (!mcp_.pinMode(trig_, McpPinMode::Output)) return false;
  if (!mcp_.pinMode(echo_, McpPinMode::Input)) return false;
  if (!mcp_.hasInterruptLine()) return true;  // polled mode needs no edge callback

  done_ = xSemaphoreCreateBinary();
  if (!done_) return false;
  return mcp_.onEdge(echo_, McpEdge::Change, [this](const McpEdgeEvent& e) {
    if (!armed_) return;
    if (e.level && !haveRise_) {
      riseUs_ = e.timeUs;
      exact_ = e.timeIsExact;
      haveRise_ = true;
    } else if (!e.level && haveRise_) {
      fallUs_ = e.timeUs;
      exact_ = exact_ && e.timeIsExact;
      armed_ = false;
      xSemaphoreGive(done_);
    }
  });
}

float SonarMcp::readCm(uint32_t timeoutMs) {
  return mcp_.hasInterruptLine() ? readCmInterrupt(timeoutMs) : readCmPolled(timeoutMs);
}

float SonarMcp::readCmInterrupt(uint32_t timeoutMs) {
  xSemaphoreTake(done_, 0);  // clear a stale result
  haveRise_ = false;
  armed_ = true;
  if (!mcp_.pulse(trig_, true, 1)) {
    armed_ = false;
    return NAN;
  }
  const bool ok = xSemaphoreTake(done_, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
  armed_ = false;
  if (!ok || !exact_) return NAN;  // no echo, or the edges merged (target too close)
  return float(fallUs_ - riseUs_) / kUsPerCm;
}

float SonarMcp::readCmPolled(uint32_t timeoutMs) {
  const int64_t limit = int64_t(timeoutMs) * 1000;
  Mcp23017::BusLock lock(mcp_);  // keep reads back-to-back
  if (!mcp_.pulse(trig_, true, 1)) return NAN;
  const int64_t start = esp_timer_get_time();

  int64_t rise = 0;
  for (;;) {
    const int64_t before = esp_timer_get_time();
    const int level = mcp_.digitalRead(echo_);
    if (level < 0) return NAN;
    if (level == 1) {
      rise = before;  // the edge happened before this read started
      break;
    }
    if (before - start > limit) return NAN;
  }
  for (;;) {
    const int64_t before = esp_timer_get_time();
    const int level = mcp_.digitalRead(echo_);
    if (level < 0) return NAN;
    if (level == 0) return float(before - rise) / kUsPerCm;
    if (before - rise > limit) return NAN;
  }
}
