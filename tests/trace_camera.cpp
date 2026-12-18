// old vs new: runs the same scripted scenarios through the original camera code and the
// refactored one, and prints everything you can see from the outside: every driver call
// and its arguments (the whole camera_config_t), every log line, every byte printed over
// serial, and the fake time of each one
//
// this one file gets built twice:
//   trace_original    -DTRACE_ORIGINAL, #includes under_test/zbcore_cam/main.cpp
//   trace_refactored  links under_test/zbcore_cam_refactored/camera_app.cpp
// the ctest check "refactor_matches_original" runs both and fails if the two outputs are
// different by even one character
//
// no gMock here on purpose: this is a scripted fake driver that just records, it doesn't
// check expectations. in both builds the forever loop stops when esp_camera_fb_get()
// throws because the script ran out

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "esp_psram.h"
#include "fake_rtos.h"

#ifdef TRACE_ORIGINAL
#include "main.cpp"  // the original has everything static inside main.cpp
#else
#include "camera_app.h"
#endif

struct StopLoop {};

// ---------- scripted fake driver ----------
static bool g_psram = true;
static esp_err_t g_init_result = ESP_OK;
static bool g_sensor_ok = true;
static sensor_t g_sensor = {};
static std::vector<std::vector<uint8_t>> g_bufs;
static std::vector<camera_fb_t> g_frames;
static std::vector<int> g_script;  // which frame to hand out next, -1 means no frame (NULL)
static size_t g_next = 0;

static void ev(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void ev(const char* fmt, ...) {
  std::printf("[t=%lld us] ", (long long)fake_rtos::now_us());
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(stdout, fmt, ap);
  va_end(ap);
  std::printf("\n");
}

static int indexOf(const camera_fb_t* fb) {
  for (size_t i = 0; i < g_frames.size(); i++)
    if (&g_frames[i] == fb) return int(i);
  return -1;
}

extern "C" {
bool esp_psram_is_initialized(void) {
  ev("psram check -> %s", g_psram ? "yes" : "no");
  return g_psram;
}

esp_err_t esp_camera_init(const camera_config_t* c) {
  ev("esp_camera_init pwdn=%d reset=%d xclk=%d sda=%d scl=%d d7..d0=%d,%d,%d,%d,%d,%d,%d,%d vsync=%d href=%d pclk=%d",
     c->pin_pwdn, c->pin_reset, c->pin_xclk, c->pin_sccb_sda, c->pin_sccb_scl, c->pin_d7, c->pin_d6, c->pin_d5,
     c->pin_d4, c->pin_d3, c->pin_d2, c->pin_d1, c->pin_d0, c->pin_vsync, c->pin_href, c->pin_pclk);
  ev("  xclk_hz=%d ledc_timer=%d ledc_channel=%d format=%d frame_size=%d quality=%d fb_count=%u fb_location=%d "
     "grab_mode=%d sccb_port=%d jpeg_buffer_size=%u",
     c->xclk_freq_hz, int(c->ledc_timer), int(c->ledc_channel), int(c->pixel_format), int(c->frame_size),
     c->jpeg_quality, unsigned(c->fb_count), int(c->fb_location), int(c->grab_mode), c->sccb_i2c_port,
     unsigned(c->jpeg_buffer_size));
  ev("  -> %d", g_init_result);
  return g_init_result;
}

sensor_t* esp_camera_sensor_get(void) {
  ev("esp_camera_sensor_get -> %s", g_sensor_ok ? "sensor" : "NULL");
  return g_sensor_ok ? &g_sensor : nullptr;
}

camera_fb_t* esp_camera_fb_get(void) {
  if (g_next >= g_script.size()) {
    ev("esp_camera_fb_get -> (script done, stopping the loop)");
    throw StopLoop{};
  }
  const int i = g_script[g_next++];
  if (i < 0) {
    ev("esp_camera_fb_get -> NULL");
    return nullptr;
  }
  ev("esp_camera_fb_get -> frame %d (%u bytes)", i, unsigned(g_frames[i].len));
  return &g_frames[i];
}

void esp_camera_fb_return(camera_fb_t* fb) {
  const int i = indexOf(fb);
  ev("esp_camera_fb_return frame %d", i);
  // acts like the driver refilling the buffer, so anything that reads the frame after
  // giving it back prints zeros and the two traces stop matching
  if (i >= 0) std::fill(g_bufs[i].begin(), g_bufs[i].end(), 0);
}
}

// ---------- scenarios ----------
static void startScenario(const char* name, bool psram, esp_err_t init, bool sensor_ok) {
  fake_rtos::reset();
  g_psram = psram;
  g_init_result = init;
  g_sensor_ok = sensor_ok;
  g_sensor = {};
  g_sensor.id.PID = 0x26;
  std::printf("\n=== start_camera: %s ===\n", name);
  const esp_err_t r = start_camera();
  ev("start_camera returned %d", r);
}

static int addFrame(size_t len, bool jpeg, int seed) {
  std::vector<uint8_t> b(len);
  for (size_t i = 0; i < len; i++) b[i] = uint8_t(i * 31 + seed * 7 + 1);
  if (jpeg && len >= 2) {
    b[0] = 0xFF;
    b[1] = 0xD8;
  }
  g_bufs.push_back(std::move(b));
  return int(g_bufs.size() - 1);
}

int main() {
  setenv("ZB_TEST_LOGS", "stdout", 1);
  std::printf("trace of %s\n",
#ifdef TRACE_ORIGINAL
              "original main.cpp"
#else
              "refactored camera_app.cpp"
#endif
  );
  // the name line above is the only line allowed to be different, the comparison skips it

  startScenario("psram, camera answers", true, ESP_OK, true);
  startScenario("no psram", false, ESP_OK, true);
  startScenario("init fails (0x106)", true, ESP_ERR_NOT_SUPPORTED, true);
  startScenario("no sensor handle", true, ESP_OK, false);

  // capture loop: warm up with a missing frame, then good, bad and missing frames, a
  // 3000 byte photo on frame 5 (enough lines to hit a watchdog pause), and a bad frame
  // landing on photo frame 10
  std::printf("\n=== camera_task ===\n");
  fake_rtos::reset();
  g_bufs.clear();
  const int w1 = addFrame(40, true, 1), w2 = addFrame(40, true, 2), w3 = addFrame(40, true, 3),
            w4 = addFrame(40, true, 4);
  const int g1 = addFrame(100, true, 10), bad1 = addFrame(3, false, 11), g2 = addFrame(100, true, 12),
            g3 = addFrame(100, true, 13), big = addFrame(3000, true, 14), g5 = addFrame(100, true, 15),
            g6 = addFrame(100, true, 16), g7 = addFrame(100, true, 17), g8 = addFrame(100, true, 18),
            bad2 = addFrame(5, false, 19);
  g_frames.clear();
  for (auto& b : g_bufs) {
    camera_fb_t fb = {};
    fb.buf = b.data();
    fb.len = b.size();
    fb.width = 800;
    fb.height = 600;
    fb.format = PIXFORMAT_JPEG;
    g_frames.push_back(fb);
  }
  g_script = {w1, -1, w2, w3, w4,                            // warm up: 5 grabs, one empty
              g1, bad1, -1, g2, g3, big, g5, g6, g7, g8, bad2};
  g_next = 0;
  try {
    camera_task(nullptr);
  } catch (const StopLoop&) {
  }
  std::printf("delays:");
  for (TickType_t d : fake_rtos::delays()) std::printf(" %u", unsigned(d));
  std::printf("\n");
  return 0;
}
