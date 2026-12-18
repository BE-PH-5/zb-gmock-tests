// tests for my new board camera program AFTER the refactor
// (under_test/zbcore_cam_refactored/, branch ben-camera-refactor on zotbins/ZotbinsCore)
//
// what's different from test_camera_bench.cpp, which tests the original main.cpp:
//   - no #include "main.cpp": camera_app.cpp gets compiled and linked like any other
//     file, and the tests call the functions declared in camera_app.h
//   - no exception trick: the loop body is handle_frame() now, which returns, so the
//     tests just call it
//   - fewer mocks: make_camera_config() and handle_frame() never touch the camera
//     driver, so those tests set no expectations at all. the mock is a StrictMock, so
//     if either one ever did call the driver the test would fail
//
// i still swap the driver functions through a link seam, because camera_app.cpp calls
// them (start_camera, warm_up_camera, camera_task) and the program has to link

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <sstream>
#include <string>
#include <vector>

#include "camera_app.h"
#include "esp_psram.h"
#include "fake_rtos.h"

using ::testing::_;
using ::testing::DoAll;
using ::testing::InSequence;
using ::testing::Return;
using ::testing::SaveArgPointee;
using ::testing::StrictMock;

// ---------- the mock and the link seam (same as test_camera_bench.cpp) ----------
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

class RefactoredTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fake_rtos::reset();
    g_drv = &drv;
    sensor.id.PID = 0x26;
  }
  void TearDown() override { g_drv = nullptr; }

  StrictMock<CameraDriverMock> drv;
  sensor_t sensor = {};
};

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

static int countOf(const std::string& text, const std::string& what) {
  int n = 0;
  for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) n++;
  return n;
}

// ======================================================================
// make_camera_config(): plain function, no mocks needed
// ======================================================================

TEST_F(RefactoredTest, PinsMatchTheNewBoardSchematic) {
  // same schematic numbers as test_camera_bench.cpp, written down separately from camera_pins.h
  const camera_config_t c = make_camera_config(true);
  EXPECT_EQ(c.pin_pwdn, -1);
  EXPECT_EQ(c.pin_reset, -1);
  EXPECT_EQ(c.pin_xclk, 33);
  EXPECT_EQ(c.pin_sccb_sda, 26);
  EXPECT_EQ(c.pin_sccb_scl, 27);
  EXPECT_EQ(c.pin_vsync, 25);
  EXPECT_EQ(c.pin_href, 39);
  EXPECT_EQ(c.pin_pclk, 36);
  EXPECT_EQ(c.pin_d0, 18);
  EXPECT_EQ(c.pin_d1, 35);
  EXPECT_EQ(c.pin_d2, 34);
  EXPECT_EQ(c.pin_d3, 19);
  EXPECT_EQ(c.pin_d4, 5);
  EXPECT_EQ(c.pin_d5, 21);
  EXPECT_EQ(c.pin_d6, 22);
  EXPECT_EQ(c.pin_d7, 23);
}

TEST_F(RefactoredTest, CameraIsSetUpForJpegAt8MHz) {
  const camera_config_t c = make_camera_config(true);
  EXPECT_EQ(c.xclk_freq_hz, 8000000);
  EXPECT_EQ(c.ledc_timer, LEDC_TIMER_0);
  EXPECT_EQ(c.ledc_channel, LEDC_CHANNEL_0);
  EXPECT_EQ(c.pixel_format, PIXFORMAT_JPEG);
  EXPECT_EQ(c.jpeg_quality, 12);
  EXPECT_EQ(c.grab_mode, CAMERA_GRAB_WHEN_EMPTY);
  EXPECT_EQ(c.sccb_i2c_port, 0);
  EXPECT_EQ(c.jpeg_buffer_size, 0u);
}

TEST_F(RefactoredTest, PsramPicksTheFrameSizeAndBuffers) {
  const camera_config_t with = make_camera_config(true);
  EXPECT_EQ(with.frame_size, FRAMESIZE_SVGA);
  EXPECT_EQ(with.fb_location, CAMERA_FB_IN_PSRAM);
  EXPECT_EQ(with.fb_count, 2u);

  const camera_config_t without = make_camera_config(false);
  EXPECT_EQ(without.frame_size, FRAMESIZE_QVGA);
  EXPECT_EQ(without.fb_location, CAMERA_FB_IN_DRAM);
  EXPECT_EQ(without.fb_count, 1u);
}

// ======================================================================
// start_camera(): the hardware part, still needs the driver mock
// ======================================================================

TEST_F(RefactoredTest, StartCameraHandsTheDriverTheSameConfig) {
  camera_config_t used = {};
  EXPECT_CALL(drv, esp_psram_is_initialized()).WillOnce(Return(false));
  EXPECT_CALL(drv, esp_camera_init(_)).WillOnce(DoAll(SaveArgPointee<0>(&used), Return(ESP_OK)));
  EXPECT_CALL(drv, esp_camera_sensor_get()).WillOnce(Return(&sensor));
  EXPECT_EQ(start_camera(), ESP_OK);
  EXPECT_EQ(used.fb_location, CAMERA_FB_IN_DRAM);  // the no psram config made it to the driver
  EXPECT_EQ(used.pin_xclk, make_camera_config(false).pin_xclk);
  EXPECT_TRUE(fake_rtos::log_contains("E cam: No PSRAM found"));
  EXPECT_TRUE(fake_rtos::log_contains("I cam: Camera on, sensor PID 0x26"));
}

TEST_F(RefactoredTest, InitFailureIsReturnedAndTheSensorIsNotTouched) {
  EXPECT_CALL(drv, esp_psram_is_initialized()).WillOnce(Return(true));
  EXPECT_CALL(drv, esp_camera_init(_)).WillOnce(Return(ESP_ERR_NOT_SUPPORTED));
  EXPECT_EQ(start_camera(), ESP_ERR_NOT_SUPPORTED);
  EXPECT_TRUE(fake_rtos::log_contains("Camera init failed: ESP_ERR_NOT_SUPPORTED"));
}

TEST_F(RefactoredTest, MissingSensorHandleIsAnError) {
  EXPECT_CALL(drv, esp_psram_is_initialized()).WillOnce(Return(true));
  EXPECT_CALL(drv, esp_camera_init(_)).WillOnce(Return(ESP_OK));
  EXPECT_CALL(drv, esp_camera_sensor_get()).WillOnce(Return(nullptr));
  EXPECT_EQ(start_camera(), ESP_FAIL);
}

// ======================================================================
// handle_frame(): no driver calls at all (the StrictMock has no expectations)
// ======================================================================

TEST_F(RefactoredTest, EveryFifthFrameIsSentAndNumbered) {
  // i check frame by frame that only frames 5 and 10 print a photo. just counting photos
  // after 10 frames isn't enough, since every 4th frame would also give 2
  std::vector<uint8_t> photo = fakeJpeg(30);
  camera_fb_t fb = frameOf(photo);
  frame_counts_t counts;
  for (uint32_t frame = 1; frame <= 10; frame++) {
    ::testing::internal::CaptureStdout();
    handle_frame(&fb, &counts);
    const std::string out = ::testing::internal::GetCapturedStdout();
    const bool sent = countOf(out, "JPEG_START") == 1;
    EXPECT_EQ(sent, frame % 5 == 0) << "frame " << frame;
    if (frame == 5) {
      EXPECT_NE(out.find("JPEG_START 1 30"), std::string::npos);
    }
    if (frame == 10) {
      EXPECT_NE(out.find("JPEG_START 2 30"), std::string::npos);
    }
  }
  EXPECT_EQ(counts.frames, 10u);
  EXPECT_EQ(counts.photos, 2u);
  EXPECT_TRUE(fake_rtos::log_contains("I cam: Frame #10: 800x600, 30 bytes"));
}

TEST_F(RefactoredTest, BadFrameIsLoggedCountedAndStillSentOnAPhotoFrame) {
  // from camera_app.cpp: "i still send it below if its a photo frame so i can look at what came through"
  std::vector<uint8_t> photo = fakeJpeg(30);
  std::vector<uint8_t> bad = {0xFC, 0x60, 0x00};
  camera_fb_t good = frameOf(photo), badFrame = frameOf(bad);
  frame_counts_t counts;
  ::testing::internal::CaptureStdout();
  for (int i = 0; i < 4; i++) handle_frame(&good, &counts);
  handle_frame(&badFrame, &counts);  // frame 5, a photo frame
  const std::string out = ::testing::internal::GetCapturedStdout();
  EXPECT_TRUE(fake_rtos::log_contains("Frame #5 is not a valid JPEG (starts with fc 60)"));
  EXPECT_NE(out.find("JPEG_START 1 3\nfc6000\nJPEG_END"), std::string::npos);
}

TEST_F(RefactoredTest, CountsCarryOverBetweenCalls) {
  // the counts live in a struct the caller owns instead of hidden globals, so a test (or
  // a second camera) can start from any point
  std::vector<uint8_t> photo = fakeJpeg(30);
  camera_fb_t fb = frameOf(photo);
  frame_counts_t counts;
  counts.frames = 14;
  counts.photos = 2;
  ::testing::internal::CaptureStdout();
  handle_frame(&fb, &counts);  // frame 15 -> photo 3
  const std::string out = ::testing::internal::GetCapturedStdout();
  EXPECT_NE(out.find("JPEG_START 3 30"), std::string::npos);
}

// ======================================================================
// warm_up_camera() and send_jpeg_over_serial()
// ======================================================================

TEST_F(RefactoredTest, WarmUpGivesBackEveryFrameItGets) {
  std::vector<uint8_t> photo = fakeJpeg(30);
  std::vector<camera_fb_t> frames(4);
  for (auto& f : frames) f = frameOf(photo);
  {
    InSequence order;
    EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(Return(&frames[0]));
    EXPECT_CALL(drv, esp_camera_fb_return(&frames[0]));
    EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(Return(nullptr));  // nothing to give back
    for (int i = 1; i < 4; i++) {
      EXPECT_CALL(drv, esp_camera_fb_get()).WillOnce(Return(&frames[i]));
      EXPECT_CALL(drv, esp_camera_fb_return(&frames[i]));
    }
  }
  warm_up_camera(5);
  EXPECT_TRUE(fake_rtos::delays().empty());  // no waiting during warm up
}

TEST_F(RefactoredTest, BigPhotoPausesEvery32LinesSoTheWatchdogDoesntFire) {
  std::vector<uint8_t> photo = fakeJpeg(29000);  // 605 lines -> 18 pauses
  camera_fb_t fb = frameOf(photo);
  ::testing::internal::CaptureStdout();
  send_jpeg_over_serial(&fb, 1);
  const std::string out = ::testing::internal::GetCapturedStdout();
  EXPECT_EQ(fake_rtos::delays(), std::vector<TickType_t>(18, 1));
  std::istringstream in(out);
  std::string line;
  std::vector<uint8_t> decoded;
  bool inside = false;
  while (std::getline(in, line)) {
    if (line == "JPEG_START 1 29000") { inside = true; continue; }
    if (line == "JPEG_END") { inside = false; continue; }
    if (!inside) continue;
    for (size_t i = 0; i + 1 < line.size(); i += 2) decoded.push_back(uint8_t(std::stoi(line.substr(i, 2), nullptr, 16)));
  }
  EXPECT_EQ(decoded, photo);
}

TEST(RefactoredIsJpeg, ChecksTheFirstTwoBytes) {
  std::vector<uint8_t> good = {0xFF, 0xD8, 0xFF, 0xE0};
  std::vector<uint8_t> shifted = {0xFC, 0x60};
  std::vector<uint8_t> one = {0xFF};
  std::vector<uint8_t> none;
  camera_fb_t a = frameOf(good), b = frameOf(shifted), c = frameOf(one), d = frameOf(none);
  EXPECT_TRUE(is_jpeg(&a));
  EXPECT_FALSE(is_jpeg(&b));
  EXPECT_FALSE(is_jpeg(&c));
  EXPECT_FALSE(is_jpeg(&d));
}

// camera_task() itself isn't unit tested here. after the split it's 8 lines of glue
// (grab, handle_frame, give back, wait) with no decisions of its own
// tests/trace_camera.cpp runs it next to the original loop and checks both do exactly
// the same thing
