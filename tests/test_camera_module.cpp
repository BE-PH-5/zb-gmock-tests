// tests for my camera module's main.cpp (BE-PH-5/zb-camera-module)
//
// every function in main.cpp is `static`, so a normal test file couldn't call them
// this file #includes main.cpp itself, which puts those functions inside this test
// program, so the tests can call on_msg(), handle_item(), send_result() and snap()
// directly. main.cpp itself doesn't change at all
//
// what gets swapped out:
//   cam_source, classifier, zb_link_send  -> gMock (link seam: this file defines those
//                                           c functions and forwards them to the mock)
//   freertos queues, ticks, esp_timer     -> fakes/fake_rtos (fake clock)
//
// "the main controller acks after 250 ms" is just an event on the fake clock:
// fake_rtos::after_us(250000, ...) calls on_msg() with an ACK, which is the same thing
// the radio task does on the real board

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include "fake_rtos.h"

// the file under test (under_test/zb_camera_module/main.cpp), unchanged
#include "main.cpp"

using ::testing::_;
using ::testing::InSequence;
using ::testing::Return;
using ::testing::StrictMock;

// ---------- the mock and the link seam ----------
class ModuleMock {
 public:
  MOCK_METHOD(esp_err_t, cam_source_grab, (cam_frame_t * f));
  MOCK_METHOD(void, cam_source_release, (cam_frame_t * f));
  MOCK_METHOD(esp_err_t, classifier_classify, (const uint8_t* jpeg, size_t len, classify_result_t* out));
  MOCK_METHOD(esp_err_t, zb_link_send, (zb_msg_t * m));
};

static ModuleMock* g_mock = nullptr;

extern "C" {
esp_err_t cam_source_grab(cam_frame_t* f) { return g_mock->cam_source_grab(f); }
void cam_source_release(cam_frame_t* f) { g_mock->cam_source_release(f); }
esp_err_t classifier_classify(const uint8_t* jpeg, size_t len, classify_result_t* out) {
  return g_mock->classifier_classify(jpeg, len, out);
}
esp_err_t zb_link_send(zb_msg_t* m) { return g_mock->zb_link_send(m); }

// copied from components/cam_source/cam_source.c. it's a pure function so there's
// nothing to fake, the tests just hand it real bytes
bool cam_frame_is_jpeg(const cam_frame_t* f) { return f->len >= 2 && f->buf[0] == 0xFF && f->buf[1] == 0xD8; }

// app_main() needs these to link, the tests never call app_main()
esp_err_t cam_source_start(void) { return ESP_OK; }
esp_err_t zb_link_start(zb_link_rx_cb_t) { return ESP_OK; }
void sim_console_start(void (*)(void)) {}
}

// ---------- matchers for zb_link_send(zb_msg_t*) ----------
MATCHER_P(IsAckFor, seq, "an ACK for seq " + std::to_string(seq)) {
  return arg->type == ZB_MSG_ACK && arg->ack.acked_seq == seq;
}
MATCHER_P(IsResultFor, item, "a RESULT for item " + std::to_string(item)) {
  return arg->type == ZB_MSG_RESULT && arg->result.item == uint32_t(item);
}

// ---------- fixture ----------
class ModuleTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fake_rtos::reset(5'000'000);  // 5 s after boot
    g_mock = &mock;
    // main.cpp's file level state, set up the same way app_main() does it
    // i reset it before every test, otherwise one test's state leaks into the next
    s_jobs = xQueueCreate(4, sizeof(uint32_t));
    s_acks = xQueueCreate(4, sizeof(uint16_t));
    s_last_req_seq = 0;
    s_last_req_item = 0;
    s_last_req_us = 0;
    s_photo_num = 0;
  }
  void TearDown() override { g_mock = nullptr; }

  // same seq rule as zb_link.c: 0 means "give it the next seq", and 0 gets skipped on wrap
  esp_err_t linkSend(zb_msg_t* m) {
    if (m->seq == 0) {
      m->seq = next_seq++;
      if (next_seq == 0) next_seq = 1;
    }
    sent.push_back(*m);
    return ESP_OK;
  }

  static zb_msg_t photoReq(uint16_t seq, uint32_t item) {
    zb_msg_t m = {};
    m.type = ZB_MSG_PHOTO_REQ;
    m.seq = seq;
    m.photo_req.item = item;
    return m;
  }
  static zb_msg_t ackFromMain(uint16_t acked_seq) {
    zb_msg_t m = {};
    m.type = ZB_MSG_ACK;
    m.seq = 500;  // main's own seq, not the one being acked
    m.ack.acked_seq = acked_seq;
    return m;
  }
  // the main controller acks `seq` delay_us from now
  void mainAcksAfter(int64_t delay_us, uint16_t seq) {
    fake_rtos::after_us(delay_us, [seq] {
      const zb_msg_t ack = ackFromMain(seq);
      on_msg(&ack);
    });
  }

  std::vector<uint32_t> queuedJobs() {
    std::vector<uint32_t> items;
    uint32_t item;
    while (xQueueReceive(s_jobs, &item, 0) == pdTRUE) items.push_back(item);
    return items;
  }

  // a photo that starts like a real jpeg (FF D8)
  static std::vector<uint8_t> fakeJpeg(size_t n) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; i++) v[i] = uint8_t(i * 7 + 3);
    v[0] = 0xFF;
    v[1] = 0xD8;
    return v;
  }
  // what the camera hands out, a frame pointing at `photo`
  auto grabGives(std::vector<uint8_t>& photo) {
    return [&photo](cam_frame_t* f) {
      f->buf = photo.data();
      f->len = photo.size();
      f->width = 800;
      f->height = 600;
      f->priv = &photo;
      return ESP_OK;
    };
  }

  StrictMock<ModuleMock> mock;
  uint16_t next_seq = 1;
  std::vector<zb_msg_t> sent;
};

// ======================================================================
// on_msg(): photo requests from the main controller
// ======================================================================

TEST_F(ModuleTest, PhotoRequestIsAckedAndQueued) {
  EXPECT_CALL(mock, zb_link_send(IsAckFor(7))).WillOnce([this](zb_msg_t* m) { return linkSend(m); });
  const zb_msg_t req = photoReq(7, 42);
  on_msg(&req);
  EXPECT_EQ(queuedJobs(), std::vector<uint32_t>{42});
}

TEST_F(ModuleTest, ResentRequestIsAckedAgainButOnlyOnePhotoIsTaken) {
  // the main controller didn't get the first ack, so it resends the same request 1 s later
  EXPECT_CALL(mock, zb_link_send(IsAckFor(7))).Times(2).WillRepeatedly([this](zb_msg_t* m) { return linkSend(m); });
  const zb_msg_t req = photoReq(7, 42);
  on_msg(&req);
  fake_rtos::advance_us(1'000'000);
  on_msg(&req);
  EXPECT_EQ(queuedJobs(), std::vector<uint32_t>{42});
}

TEST_F(ModuleTest, SameRequestTenSecondsLaterCountsAsNew) {
  // RESEND_WINDOW_US is 10 s and the check is "< 10 s", so exactly 10 s later counts as new
  // (from main.cpp: the main controller might have rebooted and started its seq over)
  EXPECT_CALL(mock, zb_link_send(IsAckFor(7))).Times(2).WillRepeatedly([this](zb_msg_t* m) { return linkSend(m); });
  const zb_msg_t req = photoReq(7, 42);
  on_msg(&req);
  fake_rtos::advance_us(10'000'000);
  on_msg(&req);
  EXPECT_EQ(queuedJobs(), (std::vector<uint32_t>{42, 42}));
}

TEST_F(ModuleTest, SameSeqForADifferentItemIsANewRequest) {
  EXPECT_CALL(mock, zb_link_send(IsAckFor(7))).Times(2).WillRepeatedly([this](zb_msg_t* m) { return linkSend(m); });
  const zb_msg_t a = photoReq(7, 42);
  const zb_msg_t b = photoReq(7, 43);
  on_msg(&a);
  on_msg(&b);
  EXPECT_EQ(queuedJobs(), (std::vector<uint32_t>{42, 43}));
}

TEST_F(ModuleTest, FirstRequestRightAfterBootIsNotMistakenForAResend) {
  // the "last request" starts out as seq 0, item 0, time 0. a request for item 0 in the
  // first 10 s after boot only gets through because zb_link never sends seq 0 (zb_link.c
  // skips it on wrap). if that ever changes, this test catches it
  fake_rtos::reset(200'000);  // 0.2 s after boot
  s_jobs = xQueueCreate(4, sizeof(uint32_t));
  s_acks = xQueueCreate(4, sizeof(uint16_t));
  EXPECT_CALL(mock, zb_link_send(IsAckFor(1))).WillOnce([this](zb_msg_t* m) { return linkSend(m); });
  const zb_msg_t req = photoReq(1, 0);
  on_msg(&req);
  EXPECT_EQ(queuedJobs(), std::vector<uint32_t>{0});
}

TEST_F(ModuleTest, FifthRequestWhileFourAreWaitingIsAckedButDropped) {
  // this pins down what the code does right now: item 5 gets an ACK (the ack goes out
  // before the queue check) but no photo and no RESULT, so the main controller thinks
  // the camera is working on it. whether that's ok depends on how main handles a RESULT
  // that never shows up
  EXPECT_CALL(mock, zb_link_send(_)).Times(5).WillRepeatedly([this](zb_msg_t* m) { return linkSend(m); });
  for (uint16_t i = 1; i <= 5; i++) {
    const zb_msg_t req = photoReq(i, 100 + i);
    on_msg(&req);
  }
  EXPECT_EQ(queuedJobs(), (std::vector<uint32_t>{101, 102, 103, 104}));
  EXPECT_TRUE(fake_rtos::log_contains("item 105 dropped"));
  ASSERT_EQ(sent.size(), 5u);
  EXPECT_EQ(sent[4].ack.acked_seq, 5);  // ...but it was acked
}

TEST_F(ModuleTest, AckFromMainGoesToTheAckQueueAndIsNotAcked) {
  // no zb_link_send expected (StrictMock), an ack never gets acked
  const zb_msg_t ack = ackFromMain(9);
  on_msg(&ack);
  uint16_t seq = 0;
  ASSERT_EQ(xQueueReceive(s_acks, &seq, 0), pdTRUE);
  EXPECT_EQ(seq, 9);
  EXPECT_TRUE(queuedJobs().empty());
}

TEST_F(ModuleTest, UnknownMessageTypeIsIgnored) {
  zb_msg_t m = {};
  m.type = ZB_MSG_RESULT;  // a RESULT is camera -> main, the camera shouldn't get one
  m.seq = 3;
  on_msg(&m);
  EXPECT_TRUE(queuedJobs().empty());
  EXPECT_EQ(uxQueueMessagesWaiting(s_acks), 0u);
}

// ======================================================================
// handle_item(): photo -> RESULT contents
// ======================================================================

TEST_F(ModuleTest, NoPhotoFromTheCameraIsCameraFail) {
  EXPECT_CALL(mock, cam_source_grab(_)).WillOnce(Return(ESP_FAIL));
  // no release (nothing was borrowed) and no classify, StrictMock checks both
  zb_result_t out = {};
  handle_item(42, &out);
  EXPECT_EQ(out.item, 42u);
  EXPECT_EQ(out.status, ZB_RESULT_CAMERA_FAIL);
  EXPECT_EQ(out.jpeg_bytes, 0u);
}

TEST_F(ModuleTest, PhotoThatIsNotAJpegIsCameraFailAndStillReleased) {
  std::vector<uint8_t> garbage = {0x00, 0x00};  // like a dead data line
  EXPECT_CALL(mock, cam_source_grab(_)).WillOnce(grabGives(garbage));
  EXPECT_CALL(mock, cam_source_release(_)).Times(1);
  zb_result_t out = {};
  handle_item(42, &out);
  EXPECT_EQ(out.status, ZB_RESULT_CAMERA_FAIL);
  EXPECT_EQ(out.jpeg_bytes, 0u);
  EXPECT_TRUE(fake_rtos::log_contains("photo is not a jpeg (starts with 00 00)"));
}

TEST_F(ModuleTest, GoodPhotoIsClassifiedBeforeItIsReleased) {
  std::vector<uint8_t> photo = fakeJpeg(25000);
  {
    // the order matters: after release the buffer belongs to the camera driver again,
    // so classifying after that would read a frame that's getting overwritten
    InSequence order;
    EXPECT_CALL(mock, cam_source_grab(_)).WillOnce(grabGives(photo));
    EXPECT_CALL(mock, classifier_classify(photo.data(), photo.size(), _))
        .WillOnce([](const uint8_t*, size_t, classify_result_t* c) {
          c->class_id = 2;
          c->confidence_pct = 87;
          return ESP_OK;
        });
    EXPECT_CALL(mock, cam_source_release(_)).Times(1);
  }
  zb_result_t out = {};
  handle_item(42, &out);
  EXPECT_EQ(out.item, 42u);
  EXPECT_EQ(out.status, ZB_RESULT_OK);
  EXPECT_EQ(out.class_id, 2);
  EXPECT_EQ(out.confidence_pct, 87);
  EXPECT_EQ(out.jpeg_bytes, 25000u);
}

TEST_F(ModuleTest, ServerFailureIsServerFailWithThePhotoSize) {
  std::vector<uint8_t> photo = fakeJpeg(25000);
  EXPECT_CALL(mock, cam_source_grab(_)).WillOnce(grabGives(photo));
  EXPECT_CALL(mock, classifier_classify(_, _, _)).WillOnce(Return(ESP_ERR_NOT_SUPPORTED));
  EXPECT_CALL(mock, cam_source_release(_)).Times(1);
  zb_result_t out = {};
  handle_item(42, &out);
  EXPECT_EQ(out.status, ZB_RESULT_SERVER_FAIL);
  EXPECT_EQ(out.jpeg_bytes, 25000u);
}

// ======================================================================
// send_result(): resend until acked (CONFIG_ZB_CAM_TRIES = 3, 300 ms each)
// ======================================================================

class SendResultTest : public ModuleTest {
 protected:
  zb_msg_t result() {
    zb_msg_t res = {};
    res.type = ZB_MSG_RESULT;
    res.result.item = 42;
    return res;
  }
};

TEST_F(SendResultTest, AckedOnTheFirstTry) {
  EXPECT_CALL(mock, zb_link_send(IsResultFor(42))).WillOnce([this](zb_msg_t* m) {
    linkSend(m);
    mainAcksAfter(5'000, m->seq);  // esp-now answers in a few ms
    return ESP_OK;
  });
  zb_msg_t res = result();
  const int64_t start = fake_rtos::now_us();
  send_result(&res);
  EXPECT_EQ(fake_rtos::now_us() - start, 5'000);  // returned as soon as the ack came
  EXPECT_TRUE(fake_rtos::log_contains("item 42 result acked (try 1)"));
}

TEST_F(SendResultTest, LateAckMeansAResendWithTheSameSeq) {
  EXPECT_CALL(mock, zb_link_send(IsResultFor(42)))
      .WillOnce([this](zb_msg_t* m) {
        linkSend(m);
        mainAcksAfter(350'000, m->seq);  // too late for the 300 ms window
        return ESP_OK;
      })
      .WillOnce([this](zb_msg_t* m) {
        linkSend(m);
        mainAcksAfter(5'000, m->seq);
        return ESP_OK;
      });
  zb_msg_t res = result();
  send_result(&res);
  ASSERT_EQ(sent.size(), 2u);
  EXPECT_EQ(sent[0].seq, sent[1].seq) << "a resend needs the same seq so main can spot the duplicate";
  EXPECT_TRUE(fake_rtos::log_contains("item 42 result acked (try 2)"));
}

TEST_F(SendResultTest, NeverAckedGivesUpAfterThreeTries) {
  EXPECT_CALL(mock, zb_link_send(IsResultFor(42))).Times(CONFIG_ZB_CAM_TRIES).WillRepeatedly([this](zb_msg_t* m) {
    return linkSend(m);
  });
  zb_msg_t res = result();
  const int64_t start = fake_rtos::now_us();
  send_result(&res);
  EXPECT_EQ(fake_rtos::now_us() - start, CONFIG_ZB_CAM_TRIES * CONFIG_ZB_CAM_ACK_TIMEOUT_MS * 1000);
  for (const auto& m : sent) EXPECT_EQ(m.seq, sent[0].seq);
  EXPECT_TRUE(fake_rtos::log_contains("never acked"));
}

TEST_F(SendResultTest, AckForAnotherSeqIsIgnored) {
  EXPECT_CALL(mock, zb_link_send(IsResultFor(42))).WillOnce([this](zb_msg_t* m) {
    linkSend(m);
    mainAcksAfter(5'000, uint16_t(m->seq + 100));  // an ack for some other frame
    mainAcksAfter(100'000, m->seq);                // the real one
    return ESP_OK;
  });
  zb_msg_t res = result();
  const int64_t start = fake_rtos::now_us();
  send_result(&res);
  EXPECT_EQ(fake_rtos::now_us() - start, 100'000);
  EXPECT_TRUE(fake_rtos::log_contains("acked (try 1)"));
}

TEST_F(SendResultTest, StaleAcksFillingTheQueueDontHideTheRealAck) {
  // 4 leftover acks from older results fill up s_acks (length 4). the real ack comes back
  // right away, before this task gets back to xQueueReceive (on the chip the radio task
  // runs first, or it's on the other core). on_msg() queues acks with a 0 timeout, so with
  // a full queue the ack would get dropped. xQueueReset() at the start of each try is what
  // makes room for it
  for (uint16_t s = 200; s < 204; s++) ASSERT_EQ(xQueueSend(s_acks, &s, 0), pdTRUE);
  EXPECT_CALL(mock, zb_link_send(IsResultFor(42))).WillOnce([this](zb_msg_t* m) {
    linkSend(m);
    const zb_msg_t ack = ackFromMain(m->seq);
    on_msg(&ack);  // arrives during the send, not after a delay
    return ESP_OK;
  });
  zb_msg_t res = result();
  send_result(&res);
  EXPECT_TRUE(fake_rtos::log_contains("acked (try 1)"));
}

TEST_F(SendResultTest, SendErrorGivesUpWithoutRetrying) {
  // pins down what happens now: a failed zb_link_send() isn't retried and the RESULT is
  // dropped (zb_link.h says retries are the caller's job)
  EXPECT_CALL(mock, zb_link_send(IsResultFor(42))).WillOnce(Return(ESP_FAIL));
  zb_msg_t res = result();
  send_result(&res);
  EXPECT_TRUE(fake_rtos::log_contains("item 42 result didn't send"));
}

TEST_F(SendResultTest, StillWorksWhenTheTickCountWrapsMidWait) {
  // main.cpp says "elapsed time with unsigned subtraction, so it still works when the tick
  // count wraps", so i start 10 ticks (100 ms) before the 32 bit tick counter wraps to 0
  // and every try's 300 ms wait crosses the wrap
  fake_rtos::reset((int64_t(1) << 32) * fake_rtos::kTickUs - 10 * fake_rtos::kTickUs);
  s_jobs = xQueueCreate(4, sizeof(uint32_t));
  s_acks = xQueueCreate(4, sizeof(uint16_t));
  ASSERT_EQ(xTaskGetTickCount(), 0xFFFFFFF6u);
  EXPECT_CALL(mock, zb_link_send(IsResultFor(42))).Times(CONFIG_ZB_CAM_TRIES).WillRepeatedly([this](zb_msg_t* m) {
    return linkSend(m);
  });
  zb_msg_t res = result();
  const int64_t start = fake_rtos::now_us();
  send_result(&res);
  EXPECT_EQ(fake_rtos::now_us() - start, CONFIG_ZB_CAM_TRIES * CONFIG_ZB_CAM_ACK_TIMEOUT_MS * 1000);
}

// ======================================================================
// snap(): photo over serial for tools/capture_photos.py
// ======================================================================

// turns the printed text back into bytes, the same way capture_photos.py does
static std::vector<uint8_t> decodeHexPhoto(const std::string& out, unsigned* num, unsigned* len) {
  std::istringstream in(out);
  std::string line;
  std::vector<uint8_t> bytes;
  bool inside = false;
  while (std::getline(in, line)) {
    if (line.rfind("JPEG_START", 0) == 0) {
      std::sscanf(line.c_str(), "JPEG_START %u %u", num, len);
      inside = true;
    } else if (line == "JPEG_END") {
      inside = false;
    } else if (inside) {
      for (size_t i = 0; i + 1 < line.size(); i += 2) bytes.push_back(uint8_t(std::stoi(line.substr(i, 2), nullptr, 16)));
    }
  }
  return bytes;
}

TEST_F(ModuleTest, SnapPrintsHexThatDecodesBackToTheSameBytes) {
  std::vector<uint8_t> photo = fakeJpeg(100);  // 100 bytes = lines of 48 + 48 + 4
  EXPECT_CALL(mock, cam_source_grab(_)).WillOnce(grabGives(photo));
  EXPECT_CALL(mock, cam_source_release(_)).Times(1);
  ::testing::internal::CaptureStdout();
  snap();
  const std::string out = ::testing::internal::GetCapturedStdout();
  unsigned num = 0, len = 0;
  EXPECT_EQ(decodeHexPhoto(out, &num, &len), photo);
  EXPECT_EQ(num, 1u);
  EXPECT_EQ(len, 100u);
  EXPECT_NE(out.find("\nJPEG_START 1 100\n"), std::string::npos);
}

TEST_F(ModuleTest, SnapWithNoPhotoPrintsNothingAndKeepsTheNumbering) {
  std::vector<uint8_t> photo = fakeJpeg(10);
  EXPECT_CALL(mock, cam_source_grab(_)).WillOnce(Return(ESP_FAIL)).WillOnce(grabGives(photo));
  EXPECT_CALL(mock, cam_source_release(_)).Times(1);  // only for the grab that worked
  ::testing::internal::CaptureStdout();
  snap();
  snap();
  const std::string out = ::testing::internal::GetCapturedStdout();
  EXPECT_NE(out.find("JPEG_START 1 10"), std::string::npos) << "the failed snap shouldn't use up photo number 1";
}
