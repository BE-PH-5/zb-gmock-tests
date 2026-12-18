# zb-gmock-tests

[![host-tests](https://github.com/BE-PH-5/zb-gmock-tests/actions/workflows/tests.yml/badge.svg)](https://github.com/BE-PH-5/zb-gmock-tests/actions/workflows/tests.yml)

Unit tests for ZotBins firmware that run on a laptop, written with GoogleTest and gMock. There's no ESP32, no flashing and no emulator involved, and all 59 checks run in about 0.2 s.

I wrote these to test the camera code I work on for [ZotBins](https://github.com/zotbins/ZotbinsCore), a smart trash bin project at UC Irvine, and to prove a refactor of that code didn't change what it does before I pushed it. I built this with help from Claude (Anthropic's AI assistant). I ran everything on my own laptop, and the refactor it checked is on the team repo as branch `ben-camera-refactor`.

## What's tested

| Test program | Code under test | What gets swapped out |
| --- | --- | --- |
| `test_sonar_mcp` (14) | `SonarMcp.cpp`, the HC-SR04 driver in the team's Mcp23017Hal library | the MCP23017 (gMock), FreeRTOS and `esp_timer` (fake clock) |
| `test_camera_module` (21) | `main.cpp` from my [zb-camera-module](https://github.com/BE-PH-5/zb-camera-module) | `cam_source`, `classifier`, `zb_link_send` (gMock), FreeRTOS queues and ticks (fake clock) |
| `test_camera_bench` (11) | my new board camera program, before the refactor | the esp32-camera driver and the PSRAM check (gMock) |
| `test_camera_bench_refactored` (12) | the same program after the refactor | the esp32-camera driver and the PSRAM check (gMock) |
| `refactor_matches_original` (1) | both versions side by side | a scripted fake driver; fails if the two behave differently in any way |

`under_test/SOURCES.md` lists the exact commit each copied file comes from.

## Running it

I use Ubuntu 24.04 in WSL. The fake headers need GCC or Clang, so Visual Studio's compiler won't build it.

```
sudo apt install -y build-essential cmake git python3
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

The first `cmake` downloads GoogleTest v1.18.0 and the esp32-camera v2.1.8 headers into `build/_deps`, so there's nothing else to install. It should end with `100% tests passed, 0 tests failed out of 59`. GitHub Actions runs the same commands on every push (`.github/workflows/tests.yml`).

Some other useful commands:

```
./build/test_camera_module --gtest_filter='SendResult*'    # run only some tests
ZB_TEST_LOGS=1 ./build/test_camera_module                   # also print the firmware's log lines
python3 tools/plant_bugs.py                                 # plant 17 bugs one at a time, check each is caught
```

## How the code gets tested without changing it

**Link seam.** gMock normally mocks virtual functions, but none of this firmware uses interfaces. So each test program defines the functions the code calls (`esp_camera_init()`, `cam_source_grab()`, `Mcp23017::digitalRead()` and so on) and forwards every call to a gMock object. The real versions are never compiled, so the linker uses mine, and the firmware files compile exactly as they are.

**`#include "main.cpp"`.** The camera programs keep their functions `static`, so only code in the same file can call them. The tests for the original versions include `main.cpp` directly so they can reach those functions. The refactored version doesn't need this, since its functions are declared in `camera_app.h`.

**Mocks vs fakes.** The gMock objects are mocks: each test says which calls it expects, with what arguments, in what order, and what they return, and `StrictMock` fails the test if anything else happens. The `fakes/` folder holds fakes, simple working versions of FreeRTOS queues, semaphores, ticks, `esp_timer_get_time()` and `ESP_LOGx` that don't check anything. Time is fake too. When the code blocks, the clock jumps forward and runs scheduled events on the way, so "the main controller acks 350 ms later" or "the echo falls 580 us after it rose" happens at an exact time and costs nothing. The fake types match the ESP32 port (32 bit `TickType_t`, 100 Hz tick, ESP-IDF v6.1.1 error codes), so things like tick wraparound behave the same as on the chip.

## The camera refactor

I split my camera program's single `main.cpp` into:

- `camera_pins.h`: the pins and the compile time pin checks
- `camera_app.h` and `camera_app.cpp`: setup, frame checks, sending photos, and the capture loop
- a `main.cpp` that only has `app_main()`

| Before | After | Why |
| --- | --- | --- |
| `start_camera()` picked every setting and did the hardware calls | `make_camera_config(have_psram)` only builds the settings; `start_camera()` does the hardware calls | Settings can be tested with a plain function call, no mocks |
| Counting, checking, logging and sending lived inside the forever loop | `handle_frame(fb, &counts)`; the loop is grab, handle, give back, wait | One frame can be tested by itself, no exception trick |
| Counters were locals of the task | A `frame_counts_t` passed in | No hidden state |

To make sure the refactor didn't change anything, `refactor_matches_original` runs both versions through the same scripted scenarios: all four startup outcomes, warm up with a missing frame, good, bad and missing frames, and a photo big enough to need a watchdog pause. It compares every driver call, every `camera_config_t` field, every log line, every printed byte and the fake time of each, and the two match exactly. The refactored files also compile with the warning flags ESP-IDF uses (`-Wall -Werror -Wextra` with its exceptions). On my laptop, `idf.py build` passed and the firmware booted in QEMU.

## Checking that the tests catch bugs

Tests that pass only mean something if they fail when the code is wrong. `tools/plant_bugs.py` copies the repo to a temp folder, makes one small, realistic mistake at a time (a halved distance constant, a frame given back before it's sent, a wrong PCLK pin, a classic tick wraparound bug and so on), rebuilds, and checks that the test meant for that mistake fails. It catches all 17. While I was building this, it also caught two of my own tests passing when they shouldn't have, and I rewrote both:

- The stale ack test still passed with `xQueueReset()` deleted, because the real ack showed up after the stale ones were already drained. It now sends the ack right away, which is the case the reset actually protects.
- The "every 5th frame" test passed with photos every 4th frame, since 10 frames give 2 photos either way. It now checks frame by frame.

## Things the tests pinned down that I want to revisit

These describe what `zb-camera-module` does right now. They might be fine, but they depend on how the main controller handles them:

1. A 5th photo request while 4 are waiting gets acked but then dropped, so the main controller never gets a result for it (`FifthRequestWhileFourAreWaitingIsAckedButDropped`).
2. If `zb_link_send()` itself fails, `send_result()` gives up without retrying (`SendErrorGivesUpWithoutRetrying`).
3. Spotting a resent request only works because the link never sends seq 0 (`FirstRequestRightAfterBootIsNotMistakenForAResend`).

## What these tests can't tell me

- The fakes are my model of FreeRTOS and the chip, not the real thing. Everything runs on one thread, so races between tasks aren't tested.
- x86-64 isn't the ESP32: `size_t` and `long` are 64 bits here and 32 bits on the chip.
- The polled sonar model assumes each I2C read takes 100 us and returns the level at the end of the read. That number comes from the library's documentation, not a measurement.
- None of this tests real hardware. My [QEMU tests](https://github.com/BE-PH-5/zb-qemu-tests) cover the firmware running on an emulated ESP32, and the camera still has to be tested on the new board once it's built.

## Layout

```
CMakeLists.txt         builds every test program and the old vs new check
fakes/                 fake FreeRTOS, esp_timer, ESP_LOGx, Arduino and ESP-IDF headers
tests/                 the test files and the old vs new trace
tools/plant_bugs.py    plants bugs one at a time to check the tests catch them
under_test/            copies of the firmware being tested (see SOURCES.md)
```

## License

The tests, fakes and tools are MIT licensed (see `LICENSE`). The files in `under_test/` keep their own authors and terms, listed in `under_test/SOURCES.md`.
