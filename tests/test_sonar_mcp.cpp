// tests for SonarMcp (the hc-sr04 driver in Mcp23017Hal), with no mcp23017, no
// hc-sr04 and no esp32
//
// how i swap out the mcp23017 without touching the hal:
// Mcp23017's functions aren't virtual, so gMock can't subclass it. instead this test
// program never compiles Mcp23017.cpp at all, it defines the Mcp23017 member functions
// itself (further down) and each one just forwards to a gMock object. the linker uses
// these, so SonarMcp.cpp gets compiled unchanged and ends up talking to the mock
// this trick is called a "link seam"
//
// i fake the ECHO pin two ways:
//   polled mode (the board as built, INT isn't routed): every digitalRead() costs
//     100 us of fake time like a real read at 400 kHz, and returns the pin level at
//     the end of that read
//   interrupt mode (after the INT rework): pulse() schedules the rise and fall edge
//     callbacks at fake times, the same way the hal's isr would hand them over

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cmath>
#include <ostream>

#include "SonarMcp.h"
#include "ZotBinsIo.h"
#include "fake_rtos.h"

using ::testing::_;
using ::testing::DoAll;
using ::testing::InSequence;
using ::testing::Return;
using ::testing::SaveArg;
using ::testing::StrictMock;

// McpPin doesn't have == or a printer. gMock needs == to match arguments like
// pinMode(kTrig, ...), and the printers make failure messages readable
// i put them here so the hal itself doesn't change
inline bool operator==(const McpPin& a, const McpPin& b) { return a.port == b.port && a.bit == b.bit; }
inline void PrintTo(const McpPin& p, std::ostream* os) {
  *os << "GP" << (p.port == McpPort::A ? 'A' : 'B') << int(p.bit);
}
inline void PrintTo(McpPinMode m, std::ostream* os) {
  *os << (m == McpPinMode::Input ? "Input" : m == McpPinMode::Output ? "Output" : "InputPullup");
}
inline void PrintTo(McpEdge e, std::ostream* os) {
  *os << (e == McpEdge::Rising ? "Rising" : e == McpEdge::Falling ? "Falling" : "Change");
}

// ---------- the mock and the link seam ----------
class MockMcp {
 public:
  MOCK_METHOD(bool, pinMode, (McpPin pin, McpPinMode mode));
  MOCK_METHOD(bool, digitalWrite, (McpPin pin, bool level));
  MOCK_METHOD(int, digitalRead, (McpPin pin));
  MOCK_METHOD(bool, pulse, (McpPin pin, bool level, uint16_t ticks));
  MOCK_METHOD(bool, onEdge, (McpPin pin, McpEdge edge, McpEdgeCallback cb));
};

static MockMcp* g_mcp = nullptr;

// these replace Mcp23017.cpp in this test program
// begin() only saves the config (so hasInterruptLine() works) and makes the bus mutex
// that BusLock needs, everything else goes straight to the mock
bool Mcp23017::begin(const Config& cfg) {
  cfg_ = cfg;
  mutex_ = xSemaphoreCreateRecursiveMutex();
  return true;
}
bool Mcp23017::pinMode(McpPin pin, McpPinMode mode) { return g_mcp->pinMode(pin, mode); }
bool Mcp23017::digitalWrite(McpPin pin, bool level) { return g_mcp->digitalWrite(pin, level); }
int Mcp23017::digitalRead(McpPin pin) { return g_mcp->digitalRead(pin); }
bool Mcp23017::pulse(McpPin pin, bool level, uint16_t ticks) { return g_mcp->pulse(pin, level, ticks); }
bool Mcp23017::onEdge(McpPin pin, McpEdge edge, McpEdgeCallback cb) { return g_mcp->onEdge(pin, edge, std::move(cb)); }

// ---------- test setup ----------
constexpr McpPin kTrig = zotbins::mcp::SONAR_TRIG;  // GPA2
constexpr McpPin kEcho = zotbins::mcp::SONAR_ECHO;  // GPB0
constexpr int64_t kReadUs = 100;                     // one digitalRead at 400 kHz (from the hal readme)
constexpr float kUsPerCm = 58.0f;                    // from the hc-sr04 datasheet
constexpr float kOneReadCm = kReadUs / kUsPerCm;     // 1.72 cm, the "+/-1.7 cm" in SonarMcp.h

class SonarTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fake_rtos::reset();
    g_mcp = &mock;
  }
  void TearDown() override { g_mcp = nullptr; }

  // StrictMock makes any call the test didn't ask for a failure
  StrictMock<MockMcp> mock;
  Mcp23017 mcp;
  SonarMcp sonar{mcp, kTrig, kEcho};
};

// ======================================================================
// begin()
// ======================================================================

TEST_F(SonarTest, BeginLatchesTrigLowBeforeMakingItAnOutput) {
  ASSERT_TRUE(mcp.begin(zotbins::mcpConfig()));  // board as built, no INT line
  {
    InSequence order;  // these have to happen in exactly this order
    EXPECT_CALL(mock, digitalWrite(kTrig, false)).WillOnce(Return(true));
    EXPECT_CALL(mock, pinMode(kTrig, McpPinMode::Output)).WillOnce(Return(true));
    EXPECT_CALL(mock, pinMode(kEcho, McpPinMode::Input)).WillOnce(Return(true));
  }
  // no onEdge expected since polled mode doesn't register a callback (StrictMock checks that)
  EXPECT_TRUE(sonar.begin());
}

TEST_F(SonarTest, BeginStopsAtTheFirstFailedBusWrite) {
  ASSERT_TRUE(mcp.begin(zotbins::mcpConfig()));
  EXPECT_CALL(mock, digitalWrite(kTrig, false)).WillOnce(Return(true));
  EXPECT_CALL(mock, pinMode(kTrig, McpPinMode::Output)).WillOnce(Return(false));
  // pinMode(kEcho, ...) shouldn't get called after the failure
  EXPECT_FALSE(sonar.begin());
}

TEST_F(SonarTest, BeginWithInterruptLineRegistersAnEchoCallback) {
  auto cfg = zotbins::mcpConfig();
  cfg.intPin = 13;  // IO13, the free gpio the hal readme suggests for the INT rework
  ASSERT_TRUE(mcp.begin(cfg));
  EXPECT_CALL(mock, digitalWrite(kTrig, false)).WillOnce(Return(true));
  EXPECT_CALL(mock, pinMode(kTrig, McpPinMode::Output)).WillOnce(Return(true));
  EXPECT_CALL(mock, pinMode(kEcho, McpPinMode::Input)).WillOnce(Return(true));
  EXPECT_CALL(mock, onEdge(kEcho, McpEdge::Change, _)).WillOnce(Return(true));
  EXPECT_TRUE(sonar.begin());
}

// ======================================================================
// readCm(), polled mode (the board as built)
// ======================================================================

class SonarPolledTest : public SonarTest {
 protected:
  void SetUp() override {
    SonarTest::SetUp();
    ASSERT_TRUE(mcp.begin(zotbins::mcpConfig()));
    EXPECT_CALL(mock, digitalWrite(kTrig, false)).WillOnce(Return(true));
    EXPECT_CALL(mock, pinMode(_, _)).Times(2).WillRepeatedly(Return(true));
    ASSERT_TRUE(sonar.begin());
  }

  // ECHO is high from rise_us to fall_us. each read costs kReadUs and returns the level
  // at the end of the read, and i also check the bus lock is held during every read
  int echoRead() {
    EXPECT_EQ(fake_rtos::recursive_locks_held(), 1) << "digitalRead outside BusLock";
    fake_rtos::advance_us(kReadUs);
    const int64_t t = fake_rtos::now_us();
    return (t >= rise_us && t < fall_us) ? 1 : 0;
  }

  // the echo starts 500 us after the trigger and lasts width_us
  void echoAfterTrigger(int64_t width_us, int64_t phase_us = 0) {
    rise_us = fake_rtos::now_us() + 500 + phase_us;
    fall_us = rise_us + width_us;
  }

  int64_t rise_us = 0;
  int64_t fall_us = 0;
};

TEST_F(SonarPolledTest, TenCentimetresIsWithinOneBusRead) {
  // 10 cm is 580 us of echo. i try 25 different phases between the echo edges and the
  // 100 us reads, and every result has to land within one read (1.72 cm), which is the
  // accuracy SonarMcp.h promises for polled mode
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillRepeatedly(Return(true));
  EXPECT_CALL(mock, digitalRead(kEcho)).WillRepeatedly([this](McpPin) { return echoRead(); });
  for (int64_t phase = 0; phase < 100; phase += 4) {
    echoAfterTrigger(580, phase);
    const float cm = sonar.readCm();
    EXPECT_NEAR(cm, 10.0f, kOneReadCm) << "phase " << phase << " us";
    fake_rtos::advance_us(60000);  // the 60 ms gap the hc-sr04 datasheet asks for
  }
  EXPECT_EQ(fake_rtos::recursive_locks_held(), 0) << "BusLock not released";
}

TEST_F(SonarPolledTest, NoEchoTimesOutAfterAbout40ms) {
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillOnce(Return(true));
  rise_us = fall_us = INT64_MAX;  // echo never goes high
  EXPECT_CALL(mock, digitalRead(kEcho)).WillRepeatedly([this](McpPin) { return echoRead(); });
  const int64_t start = fake_rtos::now_us();
  EXPECT_TRUE(std::isnan(sonar.readCm(40)));
  const int64_t took = fake_rtos::now_us() - start;
  EXPECT_GE(took, 40000);
  EXPECT_LE(took, 40000 + 2 * kReadUs);  // gives up within a read or two of the limit
}

TEST_F(SonarPolledTest, EchoStuckHighTimesOut) {
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillOnce(Return(true));
  rise_us = fake_rtos::now_us() + 500;
  fall_us = INT64_MAX;  // sensor or wiring fault, ECHO never comes back down
  EXPECT_CALL(mock, digitalRead(kEcho)).WillRepeatedly([this](McpPin) { return echoRead(); });
  EXPECT_TRUE(std::isnan(sonar.readCm(40)));
}

TEST_F(SonarPolledTest, BusErrorStopsTheReadingRightAway) {
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillOnce(Return(true));
  EXPECT_CALL(mock, digitalRead(kEcho)).WillOnce(Return(-1));  // exactly one read, then give up
  EXPECT_TRUE(std::isnan(sonar.readCm()));
  EXPECT_EQ(fake_rtos::recursive_locks_held(), 0);
}

TEST_F(SonarPolledTest, BusErrorInTheMiddleOfTheEchoIsNotAReading) {
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillOnce(Return(true));
  EXPECT_CALL(mock, digitalRead(kEcho))
      .WillOnce(Return(0))
      .WillOnce(Return(1))
      .WillOnce(Return(1))
      .WillOnce(Return(-1));
  EXPECT_TRUE(std::isnan(sonar.readCm()));
}

TEST_F(SonarPolledTest, FailedTriggerPulseReadsNothing) {
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillOnce(Return(false));
  // no digitalRead expected, StrictMock fails the test if one happens
  EXPECT_TRUE(std::isnan(sonar.readCm()));
  EXPECT_EQ(fake_rtos::recursive_locks_held(), 0);
}

// ======================================================================
// readCm(), interrupt mode (after the INT line is wired)
// ======================================================================

class SonarInterruptTest : public SonarTest {
 protected:
  void SetUp() override {
    SonarTest::SetUp();
    auto cfg = zotbins::mcpConfig();
    cfg.intPin = 13;
    ASSERT_TRUE(mcp.begin(cfg));
    EXPECT_CALL(mock, digitalWrite(kTrig, false)).WillOnce(Return(true));
    EXPECT_CALL(mock, pinMode(_, _)).Times(2).WillRepeatedly(Return(true));
    EXPECT_CALL(mock, onEdge(kEcho, McpEdge::Change, _)).WillOnce(DoAll(SaveArg<2>(&echoCb), Return(true)));
    ASSERT_TRUE(sonar.begin());
    ASSERT_TRUE(echoCb) << "begin() didn't hand a callback to onEdge()";
  }

  // what the hal's isr would hand over: an edge at fake time t, stamped with t
  void edgeAt(int64_t t, bool level, bool exact = true) {
    fake_rtos::at_us(t, [this, t, level, exact] { echoCb(McpEdgeEvent{kEcho, level, t, exact}); });
  }

  McpEdgeCallback echoCb;
};

TEST_F(SonarInterruptTest, EdgeTimestampsGiveTheExactDistance) {
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillOnce([this](McpPin, bool, uint16_t) {
    const int64_t t0 = fake_rtos::now_us();
    edgeAt(t0 + 500, true);
    edgeAt(t0 + 500 + 580, false);  // 580 us = 10 cm
    return true;
  });
  EXPECT_FLOAT_EQ(sonar.readCm(), 10.0f);
}

TEST_F(SonarInterruptTest, MergedEdgesAreRejected) {
  // timeIsExact = false means the hal couldn't stamp the edge in the isr (target closer
  // than about 3 cm), so the width can't be trusted
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillOnce([this](McpPin, bool, uint16_t) {
    const int64_t t0 = fake_rtos::now_us();
    edgeAt(t0 + 500, true);
    edgeAt(t0 + 560, false, /*exact=*/false);
    return true;
  });
  EXPECT_TRUE(std::isnan(sonar.readCm()));
}

TEST_F(SonarInterruptTest, EchoThatEndsAfterTheTimeoutIsNotAReading) {
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillOnce([this](McpPin, bool, uint16_t) {
    const int64_t t0 = fake_rtos::now_us();
    edgeAt(t0 + 500, true);
    edgeAt(t0 + 45000, false);  // after the 40 ms timeout
    return true;
  });
  const int64_t start = fake_rtos::now_us();
  EXPECT_TRUE(std::isnan(sonar.readCm(40)));
  EXPECT_EQ(fake_rtos::now_us() - start, 40000);  // pdMS_TO_TICKS(40) = 4 ticks of 10 ms
}

TEST_F(SonarInterruptTest, LateEdgeFromATimedOutReadingDoesNotLeakIntoTheNextOne) {
  // reading 1 times out, then its fall edge shows up late
  EXPECT_CALL(mock, pulse(kTrig, true, 1))
      .WillOnce([this](McpPin, bool, uint16_t) {
        const int64_t t0 = fake_rtos::now_us();
        edgeAt(t0 + 500, true);
        edgeAt(t0 + 45000, false);
        return true;
      })
      .WillOnce([this](McpPin, bool, uint16_t) {
        const int64_t t0 = fake_rtos::now_us();
        edgeAt(t0 + 500, true);
        edgeAt(t0 + 500 + 1160, false);  // 20 cm
        return true;
      });
  EXPECT_TRUE(std::isnan(sonar.readCm()));
  fake_rtos::advance_us(60000);  // the late edge arrives during this gap
  EXPECT_FLOAT_EQ(sonar.readCm(), 20.0f);
}

TEST_F(SonarInterruptTest, FailedTriggerPulseReturnsRightAway) {
  EXPECT_CALL(mock, pulse(kTrig, true, 1)).WillOnce(Return(false));
  const int64_t start = fake_rtos::now_us();
  EXPECT_TRUE(std::isnan(sonar.readCm()));
  EXPECT_EQ(fake_rtos::now_us(), start);  // didn't sit waiting for an echo
}
