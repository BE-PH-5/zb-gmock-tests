// Pin map for the ZotBins ESP-WROVER Custom board (ESP-WROVER Custom.kicad_sch).
// Use these names instead of raw port/bit numbers so a board revision only
// changes this file.

#pragma once

#include "Mcp23017.h"

namespace zotbins {

// ESP32 side of the expander.
constexpr int kI2cSda = 12;      // net label "GPIO_SCK" lands on MCP SDA (pin 13)
constexpr int kI2cScl = 14;      // net label "GPIO_SDA" lands on MCP SCL (pin 12)
constexpr uint8_t kMcpAddress = 0x20;  // A2..A0 tied to GND
constexpr int kMcpIntPin = -1;   // INTB is not routed yet; set to the ESP32 GPIO after the rework

namespace mcp {
// Port A
constexpr McpPin MAIN_SERVO_PWM{McpPort::A, 0};  // J5 pin 3
constexpr McpPin SG_SERVO_PWM{McpPort::A, 1};    // J7 pin 3
constexpr McpPin SONAR_TRIG{McpPort::A, 2};      // J3 pin 3
constexpr McpPin HX711_SCK{McpPort::A, 3};       // J4 pin 2
constexpr McpPin HX711_DT{McpPort::A, 4};        // J4 pin 3
constexpr McpPin GPA5{McpPort::A, 5};            // unused
constexpr McpPin GPA6{McpPort::A, 6};            // unused
constexpr McpPin GPA7{McpPort::A, 7};            // unused, output-only

// Port B
constexpr McpPin SONAR_ECHO{McpPort::B, 0};      // J3 pin 2
constexpr McpPin IR_BEAM{McpPort::B, 1};         // J8 pin 3, 10k pull-up R7 to 3V3
constexpr McpPin J1_PIN2{McpPort::B, 2};         // header J1
constexpr McpPin J1_PIN1{McpPort::B, 3};
constexpr McpPin J1_PIN4{McpPort::B, 4};
constexpr McpPin J1_PIN3{McpPort::B, 5};
constexpr McpPin J1_PIN6{McpPort::B, 6};
constexpr McpPin J1_PIN5{McpPort::B, 7};         // output-only
}  // namespace mcp

// Config for this board, ready to pass to Mcp23017::begin().
inline Mcp23017::Config mcpConfig() {
  Mcp23017::Config c;
  c.sda = kI2cSda;
  c.scl = kI2cScl;
  c.address = kMcpAddress;
  c.intPin = kMcpIntPin;
  c.i2cHz = 400000;
  return c;
}

}  // namespace zotbins
