// tests for my new board camera program BEFORE the refactor
// (my_camera_project/main/main.cpp on zotbins/ZotbinsCore branch ben-zotbins-board-camera)
//
// same as test_camera_module.cpp, this #includes main.cpp so its static functions
// (start_camera, is_jpeg, send_jpeg_over_serial, camera_task) can be called
// the esp32-camera driver and esp_psram_is_initialized() get swapped for a gMock object
// through a link seam. i still use the driver's real header (esp_camera.h from
// esp32-camera v2.1.8), so camera_config_t and camera_fb_t are the actual structs and
// not copies that could drift

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "fake_rtos.h"

// the file under test (under_test/zbcore_cam/main.cpp), unchanged
#include "main.cpp"

using ::testing::_;
using ::testing::DoAll;
using ::testing::InSequence;
using ::testing::Return;
using ::testing::SaveArgPointee;
using ::testing::StrictMock;

// ---------- the mock and the link seam ----------
class CameraDriverMock {
 public:
  MOCK_METHOD(esp_err_t, esp_camera_init, (const camera_config_t* config));
  MOCK_METHOD(sensor_t*, esp_camera_sensor_get, ());
  MOCK_METHOD(camera_fb_t*, esp_camera_fb_get, ());
  MOCK_METHOD(void, esp_camera_fb_return, (camera_fb_t * fb));
  MOCK_METHOD(bool, esp_psram_is_initialized, ());
};

static CameraDriverMock* g_drv = nullptr;

extern "C" {
esp_err_t esp_camera_init(const camera_config_t* config) { return g_drv->esp_camera_init(config); }
sensor_t* esp_camera_sensor_get(void) { return g_drv->esp_camera_sensor_get(); }
camera_fb_t* esp_camera_fb_get(void) { return g_drv->esp_camera_fb_get(); }
void esp_camera_fb_return(camera_fb_t* fb) { g_drv->esp_camera_fb_return(fb); }
bool esp_psram_is_initialized(void) { return g_drv->esp_psram_is_initialized(); }
}

class BenchTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fake_rtos::reset();
    g_drv = &drv;
    sensor.id.PID = 0x26;  // the ov2640's product id
  }
  void TearDown() override { g_drv = nullptr; }

  // runs start_camera() and returns the config it handed to the driver
  camera_config_t startAndCapture(bool psram) {
    camera_config_t cfg = {};
    EXPECT_CALL(drv, esp_psram_is_initialized()).WillOnce(Return(psram));
    EXPECT_CALL(drv, esp_camera_init(_)).WillOnce(DoAll(SaveArgPointee<0>(&cfg), Return(ESP_OK)));
    EXPECT_CALL(drv, esp_camera_sensor_get()).WillOnce(Return(&sensor));
    EXPECT_EQ(start_camera(), ESP_OK);
    return cfg;
  }

  StrictMock<CameraDriverMock> drv;
  sensor_t sensor = {};
};

// ======================================================================
// start_camera()
// ======================================================================

TEST_F(BenchTest, PinsMatchTheNewBoardSchematic) {
  // i wrote these numbers down separately from main.cpp on purpose. they come from the J5
  // camera header on the new board's schematic, and my pcb check on 2026-11-05 matched all
  // 14 camera signals. if someone edits a pin in main.cpp, or the board changes, this test
  // is where it shows up
  const camera_config_t c = startAndCapture(true);
  EXPECT_EQ(c.pin_pwdn, -1);  // PWDN is tied to gnd
  EXPECT_EQ(c.pin_reset, -1); // RESETB is the R13/C14 rc circuit
  EXPECT_EQ(c.pin_xclk, 33);
  EXPECT_EQ(c.pin_sccb_sda, 26);
  EXPECT_EQ(c.pin_sccb_scl, 27);
  EXPECT_EQ(c.pin_vsync, 25);
  EXPECT_EQ(c.pin_href, 39);
  EXPECT_EQ(c.pin_pclk, 36);
  // the driver's d0..d7 are the camera's Y2..Y9
  EXPECT_EQ(c.pin_d0, 18);
  EXPECT_EQ(c.pin_d1, 35);
  EXPECT_EQ(c.pin_d2, 34);
  EXPECT_EQ(c.pin_d3, 19);
  EXPECT_EQ(c.pin_d4, 5);
  EXPECT_EQ(c.pin_d5, 21);
  EXPECT_EQ(c.pin_d6, 22);
  EXPECT_EQ(c.pin_d7, 23);
}

TEST_F(BenchTest, CameraIsSetUpForJpegAt8MHz) {
  const camera_config_t c = startAndCapture(true);
  EXPECT_EQ(c.xclk_freq_hz, 8000000);
  EXPECT_EQ(c.ledc_timer, LEDC_TIMER_0);
  EXPECT_EQ(c.ledc_channel, LEDC_CHANNEL_0);
  EXPECT_EQ(c.pixel_format, PIXFORMAT_JPEG);
  EXPECT_EQ(c.jpeg_quality, 12);
  EXPECT_EQ(c.grab_mode, CAMERA_GRAB_WHEN_EMPTY);
  EXPECT_EQ(c.sccb_i2c_port, 0);      // left at zero by "= {}"
  EXPECT_EQ(c.jpeg_buffer_size, 0u);  // 0 means use the driver default
}

TEST_F(BenchTest, WithPsramItUses800x600AndTwoBuffersInPsram) {
  const camera_config_t c = startAndCapture(true);
  EXPECT_EQ(c.frame_size, FRAMESIZE_SVGA);
  EXPECT_EQ(c.fb_location, CAMERA_FB_IN_PSRAM);
  EXPECT_EQ(c.fb_count, 2u);
  EXPECT_FALSE(fake_rtos::log_contains("No PSRAM"));
}

TEST_F(BenchTest, WithoutPsramItFallsBackTo320x240InDramAndLogsAnError) {
  const camera_config_t c = startAndCapture(false);
  EXPECT_EQ(c.frame_size, FRAMESIZE_QVGA);
  EXPECT_EQ(c.fb_location, CAMERA_FB_IN_DRAM);
  EXPECT_EQ(c.fb_count, 1u);
  EXPECT_TRUE(fake_rtos::log_contains("E cam: No PSRAM found"));
}

TEST_F(BenchTest, InitFailureIsReturnedAndTheSensorIsNotTouched) {
  // 0x106 is what my esp32-cam gave when it had the wrong pins (2026-11-02)
  EXPECT_CALL(drv, esp_psram_is_initialized()).WillOnce(Return(true));
  EXPECT_CALL(drv, esp_camera_init(_)).WillOnce(Return(ESP_ERR_NOT_SUPPORTED));
  // no esp_camera_sensor_get expected (StrictMock checks it)
  EXPECT_EQ(start_camera(), ESP_ERR_NOT_SUPPORTED);
  EXPECT_TRUE(fake_rtos::log_contains("Camera init failed: ESP_ERR_NOT_SUPPORTED"));
}

TEST_F(BenchTest, MissingSensorHandleIsAnError) {
  EXPECT_CALL(drv, esp_psram_is_initialized()).WillOnce(Return(true));
  EXPECT_CALL(drv, esp_camera_init(_)).WillOnce(Return(ESP_OK));
  EXPECT_CALL(drv, esp_camera_sensor_get()).WillOnce(Return(nullptr));
  EXPECT_EQ(start_camera(), ESP_FAIL);
}

// ======================================================================
// is_jpeg() and send_jpeg_over_serial()
// ======================================================================

static camera_fb_t frameOf(std::vector<uint8_t>& bytes) {
  camera_fb_t fb = {};
  fb.buf = bytes.data();
  fb.len = bytes.size();
  fb.width = 800;
  fb.height = 600;
  fb.format = PIXFORMAT_JPEG;
  return fb;
}

static std::vector<uint8_t> fakeJpeg(size_t n) {
  std::vector<uint8_t> v(n);
  for (size_t i = 0; i < n; i++) v[i] = uint8_t(i * 13 + 1);
  v[0] = 0xFF;
  v[1] = 0xD8;
  return v;
}

TEST(IsJpeg, ChecksTheFirstTwoBytes) {
  std::vector<uint8_t> good = {0xFF, 0xD8, 0xFF, 0xE0};
  std::vector<uint8_t> shifted = {0xFC, 0x60};  // FF D8 shifted left 2 bits, what the old Y0-Y7 wiring would read
  std::vector<uint8_t> one = {0xFF};
  std::vector<uint8_t> none;
  camera_fb_t a = frameOf(good), b = frameOf(shifted), c = frameOf(one), d = frameOf(none);
  EXPECT_TRUE(is_jpeg(&a));
  EXPECT_FALSE(is_jpeg(&b));
  EXPECT_FALSE(is_jpeg(&c));
  EXPECT_FALSE(is_jpeg(&d));
}

TEST_F(BenchTest, BigPhotoPausesEvery32LinesSoTheWatchdogDoesntFire) {
  // 29,000 bytes (about the biggest photo i got on the esp32-cam) is 605 lines of 48 bytes,
  // so 18 one tick pauses (lines 32, 64, ... 576) which adds 180 ms, matching the "only adds
  // like 0.2 s per photo" comment in main.cpp
  std::vector<uint8_t> photo = fakeJpeg(29000);
  camera_fb_t fb = frameOf(photo);
  ::testing::internal::CaptureStdout();
  send_jpeg_over_serial(&fb, 1);
  const std::string out = ::testing::internal::GetCapturedStdout();

  EXPECT_EQ(fake_rtos::delays(), std::vector<TickType_t>(18, 1));

  // and the text has to decode back to the same bytes, 96 hex chars per full line
  std::istringstream in(out);
  std::string line;
  std::vector<uint8_t> decoded;
  int lines = 0;
  bool inside = false;
  while (std::getline(in, line)) {
    if (line == "JPEG_START 1 29000") { inside = true; continue; }
    if (line == "JPEG_END") { inside = false; continue; }
    if (!inside) continue;
    lines++;
    if (lines < 605) {
      EXPECT_EQ(line.size(), 96u) << "line " << lines;
    }
    for (size_t i = 0; i + 1 < line.size(); i += 2) decoded.push_back(uint8_t(std::stoi(line.substr(i, 2), nullptr, 16)));
  }
  EXPECT_EQ(lines, 605);
  EXPECT_EQ(decoded, photo);
}

// ======================================================================
// camera_task(): the forever loop
// ======================================================================
// camera_task() never returns. to test it without changing it, the mock throws StopLoop
// from esp_camera_fb_get() once the test has seen enough, and the test catches it
// this works with gcc and clang. msvc's usual /EHsc setting assumes extern "C" functions
// never throw, so the trick isn't safe there (that's one reason i use wsl)
// the refactored version doesn't need this trick, see test_camera_bench_refactored.cpp

struct StopLoop {};

// once a frame is returned the driver can refill it. this wipes the bytes like a refill
// would, so code that used a frame after giving it back would print zeros instead of
// the photo and the test would catch it
static void driverRefills(camera_fb_t* fb) { std::fill(fb->buf, fb->buf + fb->len, 0); }

TEST_F(BenchTest, WarmUpThenEveryFifthFrameIsSentAndEveryFrameIsReturned) {
  const std::vector<uint8_t> original = fakeJpeg(30);
  std::vector<std::vector<uint8_t>> buffers(10, original);  // each frame has its own buffer
  std::vector<camera_fb_t> frames(10);
  for (int i = 0; i < 10; i++) frames[i] = frameOf(buffers[i]);
  {
    InSequence order;
    for (int i = 0; i < 10; i++) {  // 5 warm up frames, then frames 1..5
      EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(Return(&frames[i]));
      // the same frame goes back, exactly once
      EXPECT_CALL(drv, esp_camera_fb_return(&frames[i])).WillOnce(driverRefills);
    }
    EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(::testing::Throw(StopLoop{}));
  }
  ::testing::internal::CaptureStdout();
  EXPECT_THROW(camera_task(nullptr), StopLoop);
  const std::string out = ::testing::internal::GetCapturedStdout();

  // only frame 5 is sent, as photo 1, and it was sent before the frame went back
  EXPECT_NE(out.find("JPEG_START 1 30"), std::string::npos);
  EXPECT_EQ(out.find("JPEG_START 2"), std::string::npos);
  const size_t hex_at = out.find("JPEG_START 1 30\n") + std::string("JPEG_START 1 30\n").size();
  const std::string hex = out.substr(hex_at, 60);
  std::vector<uint8_t> printed;
  for (size_t i = 0; i < hex.size(); i += 2) printed.push_back(uint8_t(std::stoi(hex.substr(i, 2), nullptr, 16)));
  EXPECT_EQ(printed, original);
  // no delay during warm up, then 2 s (200 ticks) after each of the 5 frames
  EXPECT_EQ(fake_rtos::delays(), std::vector<TickType_t>(5, 200));
}

TEST_F(BenchTest, NoFrameIsLoggedAndRetriedAfterTwoSeconds) {
  std::vector<uint8_t> photo = fakeJpeg(30);
  std::vector<camera_fb_t> warm(5);
  for (auto& f : warm) f = frameOf(photo);
  {
    InSequence order;
    for (auto& f : warm) {
      EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(Return(&f));
      EXPECT_CALL(drv, esp_camera_fb_return(&f));
    }
    EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(Return(nullptr));  // nothing to return
    EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(::testing::Throw(StopLoop{}));
  }
  EXPECT_THROW(camera_task(nullptr), StopLoop);
  EXPECT_TRUE(fake_rtos::log_contains("Failed to take a picture"));
  EXPECT_EQ(fake_rtos::delays(), std::vector<TickType_t>{200});
}

TEST_F(BenchTest, BadFrameIsLoggedButStillReturned) {
  std::vector<uint8_t> photo = fakeJpeg(30);
  std::vector<uint8_t> bad = {0xFC, 0x60, 0x00};
  std::vector<camera_fb_t> warm(5);
  for (auto& f : warm) f = frameOf(photo);
  camera_fb_t badFrame = frameOf(bad);
  {
    InSequence order;
    for (auto& f : warm) {
      EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(Return(&f));
      EXPECT_CALL(drv, esp_camera_fb_return(&f));
    }
    EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(Return(&badFrame));
    EXPECT_CALL(drv, esp_camera_fb_return(&badFrame));
    EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(::testing::Throw(StopLoop{}));
  }
  EXPECT_THROW(camera_task(nullptr), StopLoop);
  EXPECT_TRUE(fake_rtos::log_contains("Frame #1 is not a valid JPEG (starts with fc 60)"));
}
