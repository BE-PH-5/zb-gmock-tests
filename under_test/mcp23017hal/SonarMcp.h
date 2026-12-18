// HC-SR04 ultrasonic ranger driven through the MCP23017.
//
// Why NewPing and pulseIn() fail here: they busy-wait on the ECHO pin and time it
// with the CPU clock, which needs a pin read every few microseconds. A read
// through the expander takes about 100 us.
//
// TRIG: one 2-byte byte-mode write gives a 1-tick pulse (22.5 us at 400 kHz;
// the datasheet minimum is 10 us).
//
// ECHO, with the INT line wired (Mcp23017::Config::intPin >= 0):
// interrupt-on-change asserts INT within 600 ns of each ECHO edge (TGPINT), and
// the ESP32 ISR timestamps it. Width = fall - rise, so accuracy is set by ISR
// latency (a few us, about 0.1 cm). The HAL must read INTCAP (~100 us) between
// the two edges, so targets closer than about 3 cm return NAN.
//
//   TRIG  _/‾\_______________________________________
//   ECHO  ______/‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾\___________   58 us per cm
//   INT   ‾‾‾‾‾‾\_____/‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾\_____/‾‾‾‾   (released when INTCAP is read)
//               ^ISR t_rise               ^ISR t_fall
//
// ECHO without the INT line (board as built): the driver polls GPIOB and stamps
// each read with esp_timer, so resolution is one bus read, about +/-1.7 cm.

#pragma once

#include <cmath>

#include "Mcp23017.h"
#include "freertos/semphr.h"

class SonarMcp {
 public:
  SonarMcp(Mcp23017& mcp, McpPin trig, McpPin echo) : mcp_(mcp), trig_(trig), echo_(echo) {}

  bool begin();
  // Blocking. Returns NAN on timeout, no echo, or a target too close to time.
  // Leave at least 60 ms between calls (HC-SR04 datasheet).
  float readCm(uint32_t timeoutMs = 40);

 private:
  float readCmInterrupt(uint32_t timeoutMs);
  float readCmPolled(uint32_t timeoutMs);

  Mcp23017& mcp_;
  McpPin trig_, echo_;
  SemaphoreHandle_t done_ = nullptr;
  volatile bool armed_ = false;
  volatile bool haveRise_ = false;
  volatile bool exact_ = true;
  int64_t riseUs_ = 0;
  int64_t fallUs_ = 0;
};
