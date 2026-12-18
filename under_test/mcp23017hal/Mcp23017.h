// MCP23017 hardware abstraction layer for the ZotBins ESP32-WROVER board.
//
// Code that uses this layer never builds I2C transactions itself. It works with
// three kinds of operation:
//
//   1. Pins          pinMode / digitalWrite / digitalRead, like the Arduino API.
//   2. Edge events   onEdge(): a callback with the pin level and a microsecond
//                    timestamp, driven by the expander's INT line (or polling).
//   3. Waveforms     pulse / writeWave / sampleWave: several pin changes packed
//                    into ONE I2C transaction so the I2C hardware, not the CPU,
//                    sets the timing.
//
// Timing model (MCP23017 datasheet DS20001952D, section 3.2.1 "Byte mode"):
// begin() sets IOCON.BANK = 1 and IOCON.SEQOP = 1, so the register pointer stays
// on one register. Every extra byte in a write then updates OLAT, and every extra
// byte in a read returns GPIO again. The pins change on the ACK of each byte
// (TGPOV <= 500 ns), so one byte = one "tick" = 9 SCL periods:
//   400 kHz -> 22.5 us per tick      1 MHz -> 9 us per tick
// Ticks inside one transaction are clocked by the I2C peripheral and are not
// affected by interrupts or other tasks. Gaps BETWEEN transactions are not
// controlled, so anything timing-critical must fit in a single call.

#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <functional>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

enum class McpPort : uint8_t { A = 0, B = 1 };

struct McpPin {
  McpPort port;
  uint8_t bit;  // 0..7 (GPx0..GPx7)
  constexpr uint8_t mask() const { return uint8_t(1u << bit); }
};

enum class McpPinMode : uint8_t { Input, InputPullup, Output };
enum class McpEdge : uint8_t { Rising, Falling, Change };

struct McpEdgeEvent {
  McpPin pin;
  bool level;        // pin level captured by the expander at the change (INTCAP)
  int64_t timeUs;    // esp_timer_get_time() when the change was seen
  bool timeIsExact;  // true: taken in the INT-line ISR (within a few us of the edge)
                     // false: taken at a poll or after a merged interrupt (coarse)
};

using McpEdgeCallback = std::function<void(const McpEdgeEvent&)>;

class Mcp23017 {
 public:
  struct Config {
    TwoWire* wire = &Wire;
    int sda = -1;                 // -1 = the TwoWire default pin
    int scl = -1;
    uint32_t i2cHz = 400000;      // 100k, 400k or up to 1 MHz on the ESP32
    uint8_t address = 0x20;       // 0x20 + A2..A0
    int intPin = -1;              // ESP32 GPIO wired to INTA/INTB; -1 = poll instead
    uint32_t pollPeriodMs = 5;    // used only when intPin < 0
    UBaseType_t taskPriority = 10;
    BaseType_t taskCore = 1;
  };

  // Largest waveform that fits the ESP32 I2C FIFO together with the address and
  // register bytes. Longer transfers may pause the bus while the FIFO refills,
  // which would stretch a tick, so the waveform calls refuse them.
  static constexpr size_t kMaxWaveTicks = 30;

  // Configures the expander: byte mode, mirrored INT, every pin an input with
  // outputs latched low. Safe to call after an ESP32-only reset.
  bool begin(const Config& cfg);
  bool begin() { return begin(Config()); }

  // ---- Pins ---------------------------------------------------------------
  // GPA7 and GPB7 are output-only on the MCP23017 (datasheet Rev D);
  // pinMode() returns false if you ask for an input there.
  bool pinMode(McpPin pin, McpPinMode mode);
  bool digitalWrite(McpPin pin, bool level);
  int digitalRead(McpPin pin);                              // 0, 1, or -1 on bus error
  bool writePort(McpPort port, uint8_t mask, uint8_t value); // several outputs in one write
  int readPort(McpPort port);                               // 0..255, or -1 on bus error

  // ---- Edge events --------------------------------------------------------
  // Callbacks run in the HAL's service task, not in an ISR, so they may call
  // back into this object. Keep them short: they delay the next event.
  bool onEdge(McpPin pin, McpEdge edge, McpEdgeCallback cb);
  void removeEdge(McpPin pin);
  bool hasInterruptLine() const { return cfg_.intPin >= 0; }

  // ---- Waveforms (one I2C transaction each) -------------------------------
  // Drive `pin` to `level` for `ticks` ticks, then return it to the level it had
  // before. Sends ticks + 1 bytes. The pin must already be an output.
  bool pulse(McpPin pin, bool level, uint16_t ticks = 1);
  // levels[i] gives the state of the bits in `mask` during tick i. Bits outside
  // `mask` keep their current output level for the whole waveform.
  bool writeWave(McpPort port, uint8_t mask, const uint8_t* levels, size_t ticks);
  // Read the port `ticks` times, one tick apart. out[i] = port pins at tick i.
  bool sampleWave(McpPort port, uint8_t* out, size_t ticks);
  // Nominal tick length. The ESP32's real SCL rate is usually a little lower
  // than configured, so measure it on a scope before relying on the last few %.
  uint32_t tickNs() const { return uint32_t(9000000000ULL / cfg_.i2cHz); }

  // Hold the bus across several calls so no other task interleaves, for example
  // around a whole HX711 read. Recursive: HAL calls inside the scope still work.
  class BusLock {
   public:
    explicit BusLock(Mcp23017& m) : m_(m) { xSemaphoreTakeRecursive(m_.mutex_, portMAX_DELAY); }
    ~BusLock() { xSemaphoreGiveRecursive(m_.mutex_); }
    BusLock(const BusLock&) = delete;
    BusLock& operator=(const BusLock&) = delete;
   private:
    Mcp23017& m_;
  };

 private:
  // Register offsets with IOCON.BANK = 1 (datasheet Table 3-4).
  // Port A registers are 0x00..0x0A and port B registers are 0x10..0x1A.
  enum Reg : uint8_t {
    IODIR = 0x00, IPOL = 0x01, GPINTEN = 0x02, DEFVAL = 0x03, INTCON = 0x04,
    IOCON = 0x05, GPPU = 0x06, INTF = 0x07, INTCAP = 0x08, GPIO = 0x09, OLAT = 0x0A,
  };
  static uint8_t reg(McpPort p, Reg r) { return uint8_t((uint8_t(p) << 4) | r); }
  static int idx(McpPort p) { return int(p); }

  bool writeReg(uint8_t r, uint8_t v);
  int readReg(uint8_t r);
  bool writeBurst(uint8_t r, const uint8_t* data, size_t n);  // byte mode: every byte lands in r
  bool sampleWaveRaw(uint8_t r, uint8_t* out, size_t n);      // byte mode: every byte read from r

  void serviceLoop();
  void handleInterrupt(int64_t timeUs, bool exact);
  void pollForChanges();
  static void taskThunk(void* arg);
  static void IRAM_ATTR isrThunk(void* arg);

  Config cfg_;
  SemaphoreHandle_t mutex_ = nullptr;
  TaskHandle_t task_ = nullptr;
  portMUX_TYPE timeMux_ = portMUX_INITIALIZER_UNLOCKED;
  volatile int64_t lastIntUs_ = 0;

  // Shadow copies so writes never need a read-modify-write over the bus.
  uint8_t iodir_[2] = {0xFF, 0xFF};
  uint8_t gppu_[2] = {0, 0};
  uint8_t olat_[2] = {0, 0};
  uint8_t gpinten_[2] = {0, 0};
  uint8_t lastLevels_[2] = {0, 0};  // poll mode only

  McpEdge edge_[2][8] = {};
  McpEdgeCallback cb_[2][8];
  uint8_t watched_[2] = {0, 0};     // bits with a registered callback
};
