/**
 * @file tests/unit/remote_ultra/test_adaptive_bitrate.cpp
 * @brief Tests for the adaptive bitrate controller, most of them on a simulated link.
 */

// test includes, without tests_common.h so that this file and the controller also build alone
#include <lizardbyte/common/testing.h>

// standard includes
#include <algorithm>
#include <random>
#include <string>
#include <vector>

// local includes
#include <src/remote_ultra/adaptive_bitrate.h>

using namespace std::literals;
using namespace remote_ultra::adaptive_bitrate;

namespace {
  constexpr int FPS = 60;
  constexpr int PACKET_BYTES = 1400;
  constexpr double QUEUE_BYTES = 150'000;

  /**
   * @brief A 60 FPS stream with 20% FEC over a link with a rate limit, a queue and random loss.
   */
  struct link_t {
    explicit link_t(int ceiling):
        controller {ceiling, now} {}

    void run(std::chrono::seconds duration) {
      lowest = highest = controller.bitrate();
      for (int frame = 0; frame < duration.count() * FPS; ++frame) {
        now += std::chrono::duration_cast<clock::duration>(1s) / FPS;
        send_frame();
        stats.rtt = 20ms + std::chrono::milliseconds {static_cast<int>(queue * 8 / capacity)};
        controller.update(now, stats);
        lowest = std::min(lowest, controller.bitrate());
        highest = std::max(highest, controller.bitrate());
      }
    }

    // Rate on the wire at the current bitrate in kbps, FEC included
    double wire_rate() const {
      return controller.bitrate() * use * 1.2;
    }

    double capacity = 100'000;  // kbps
    double loss = 0;
    double use = 1;  // share of the bitrate the encoder needs

    int lowest = 0;
    int highest = 0;
    clock::time_point now {};
    controller_t controller;

  private:
    void send_frame() {
      queue = std::max(0.0, queue - capacity * 1000 / 8 / FPS);

      const int bytes = static_cast<int>(controller.bitrate() * use * 1000 / 8 / FPS);
      const int data = bytes / PACKET_BYTES + 1;
      const int parity = std::max(2, (data * 20 + 99) / 100);
      int received = 0;
      for (int packet = 0; packet < data + parity; ++packet) {
        const bool dropped = rng() < loss * 4294967296.0;
        if (!dropped && queue + PACKET_BYTES <= QUEUE_BYTES) {
          queue += PACKET_BYTES;
          ++received;
        }
      }

      stats.encoded_bytes += bytes;
      stats.packets_sent += data + parity;
      // A client reports nothing about a frame it never saw
      if (received) {
        stats.packets_lost += data + parity - received;
        stats.frames_lost += received < data;
      }
    }

    double queue = 0;
    std::mt19937 rng {1};
    stats_t stats {};
  };

  /**
   * @brief Feeds the controller one hand-made window per second.
   */
  struct windows_t {
    explicit windows_t(int ceiling):
        controller {ceiling, now} {}

    std::optional<int> next(int packets_lost, int frames_lost, std::chrono::milliseconds rtt = 20ms) {
      now += 1s;
      stats.encoded_bytes += controller.bitrate() * 1000 / 8;
      stats.packets_sent += 1000;
      stats.packets_lost += packets_lost;
      stats.frames_lost += frames_lost;
      stats.rtt = rtt;
      return controller.update(now, stats);
    }

    clock::time_point now {};
    stats_t stats {};
    controller_t controller;
  };
}  // namespace

TEST(AdaptiveBitrateTests, KeepsTheClientBitrateOnACleanLink) {
  link_t link {20'000};
  link.run(120s);
  EXPECT_EQ(link.lowest, 20'000);
  EXPECT_EQ(link.highest, 20'000);
}

TEST(AdaptiveBitrateTests, FitsTheLinkWithinSixSecondsOfADrop) {
  link_t link {20'000};
  link.capacity = 25'000;
  link.run(30s);
  link.capacity = 8'000;
  link.run(6s);
  EXPECT_LE(link.wire_rate(), 8'000);
}

TEST(AdaptiveBitrateTests, RecoversWithinAMinuteOfTheLink) {
  link_t link {20'000};
  link.capacity = 8'000;
  link.run(60s);
  ASSERT_LT(link.controller.bitrate(), 10'000);
  link.capacity = 25'000;
  link.run(60s);
  EXPECT_GE(link.controller.bitrate(), 18'000);
}

TEST(AdaptiveBitrateTests, NeverExceedsTheCeilingWhileRecovering) {
  link_t link {20'000};
  link.capacity = 8'000;
  link.run(30s);
  link.capacity = 100'000;
  link.run(180s);
  EXPECT_EQ(link.highest, 20'000);
}

TEST(AdaptiveBitrateTests, ToleratesLightRandomLoss) {
  link_t link {20'000};
  link.loss = 0.03;
  link.run(300s);
  EXPECT_GE(link.lowest, 16'000);
}

TEST(AdaptiveBitrateTests, RestoresTheBitrateWhenCutsDoNotReduceTheLoss) {
  link_t link {20'000};
  link.loss = 0.15;
  link.run(10s);
  EXPECT_LT(link.lowest, 20'000);
  link.run(50s);
  EXPECT_EQ(link.lowest, 20'000);
}

TEST(AdaptiveBitrateTests, CutsForAQueueWhileIgnoringRandomLoss) {
  link_t link {20'000};
  link.loss = 0.15;
  link.run(10s);
  ASSERT_EQ(link.controller.bitrate(), 20'000);
  link.capacity = 8'000;
  link.run(10s);
  EXPECT_LT(link.controller.bitrate(), 20'000);
}

TEST(AdaptiveBitrateTests, DoesNotGrowOnAStaticScreen) {
  link_t link {20'000};
  link.capacity = 8'000;
  link.run(30s);
  link.capacity = 100'000;
  link.use = 0.1;
  link.run(1s);  // the window in progress still holds full frames
  const int before = link.controller.bitrate();
  ASSERT_LT(before, 20'000);
  link.run(120s);
  EXPECT_EQ(link.highest, before);
}

TEST(AdaptiveBitrateTests, StopsAtTheFloor) {
  link_t link {20'000};
  link.capacity = 500;
  link.run(120s);
  EXPECT_EQ(link.lowest, 2'000);
}

TEST(AdaptiveBitrateTests, NeverChangesABitrateBelowTheFloor) {
  link_t link {1'500};
  link.capacity = 500;
  link.run(120s);
  EXPECT_EQ(link.lowest, 1'500);
  EXPECT_EQ(link.highest, 1'500);
}

TEST(AdaptiveBitrateTests, ActsOncePerSecond) {
  controller_t controller {20'000, {}};
  const stats_t lossy {1'000'000, 1000, 200, 10, 20ms};
  EXPECT_EQ(controller.update(clock::time_point {999ms}, lossy), std::nullopt);
  EXPECT_NE(controller.update(clock::time_point {1s}, lossy), std::nullopt);
}

TEST(AdaptiveBitrateTests, IgnoresASingleLostFrame) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(20, 1), std::nullopt);
}

TEST(AdaptiveBitrateTests, CutsAQuarterForTwoLostFrames) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(20, 2), 15'000);
}

TEST(AdaptiveBitrateTests, CutsForLossAboveTenPercent) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(100, 0), std::nullopt);
  EXPECT_EQ(windows.next(101, 0), 15'000);
}

TEST(AdaptiveBitrateTests, CutsBelowWhatGotThroughUnderHeavyLoss) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(500, 30), 9'000);
}

TEST(AdaptiveBitrateTests, CutsForTheThirdSlowWindow) {
  windows_t windows {20'000};
  windows.next(0, 0);
  EXPECT_EQ(windows.next(0, 0, 60ms), std::nullopt);
  EXPECT_EQ(windows.next(0, 0, 60ms), std::nullopt);
  EXPECT_EQ(windows.next(0, 0, 60ms), 15'000);
}

TEST(AdaptiveBitrateTests, HoldsThreeSecondsAfterACut) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(20, 2), 15'000);
  EXPECT_EQ(windows.next(20, 2), std::nullopt);
  EXPECT_EQ(windows.next(20, 2), std::nullopt);
  EXPECT_EQ(windows.next(20, 2), 11'250);
}

TEST(AdaptiveBitrateTests, DoesNotTakeLossAfterCutsForDelayAsRandom) {
  windows_t windows {20'000};
  windows.next(0, 0);
  for (int i = 0; i < 6; ++i) {
    windows.next(0, 0, 60ms);
  }
  ASSERT_EQ(windows.controller.bitrate(), 11'250);
  windows.next(0, 0);
  windows.next(0, 0);
  EXPECT_EQ(windows.next(200, 10), 8'100);
}

TEST(AdaptiveBitrateTests, DoesNotTakeLossAsRandomWhenADelayCameBetweenTheCuts) {
  windows_t windows {20'000};
  windows.next(0, 0);
  EXPECT_EQ(windows.next(200, 10), 14'400);
  windows.next(200, 10, 60ms);
  windows.next(200, 10, 60ms);
  EXPECT_EQ(windows.next(200, 10, 60ms), 10'368);
  windows.next(200, 10);
  windows.next(200, 10);
  EXPECT_EQ(windows.next(200, 10), 7'464);
}

TEST(AdaptiveBitrateTests, RaisesEveryTwoSecondsAfterFiveCleanWindows) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(20, 2), 15'000);
  for (int i = 0; i < 4; ++i) {
    EXPECT_EQ(windows.next(0, 0), std::nullopt);
  }
  EXPECT_EQ(windows.next(0, 0), 15'750);
  EXPECT_EQ(windows.next(0, 0), std::nullopt);
  EXPECT_EQ(windows.next(0, 0), 16'537);
}

TEST(AdaptiveBitrateTests, AcceptsARouteThatBecameLonger) {
  windows_t windows {20'000};
  windows.next(0, 0, 20ms);
  std::vector<int> path;
  for (int i = 0; i < 180; ++i) {
    if (const auto bitrate = windows.next(0, 0, 90ms)) {
      path.push_back(*bitrate);
    }
  }
  EXPECT_EQ(path, (std::vector {15'000, 11'250, 10'000, 10'500, 11'025, 11'576, 12'154, 12'761, 13'399, 14'068, 14'771, 15'509, 16'284, 17'098, 17'952, 18'849, 19'791, 20'000}));
}

TEST(AdaptiveBitrateTests, IgnoresAStallThatEnetSmoothsOverTwoWindows) {
  windows_t windows {20'000};
  windows.next(0, 0);
  EXPECT_EQ(windows.next(0, 0, 80ms), std::nullopt);
  EXPECT_EQ(windows.next(0, 0, 66ms), std::nullopt);
  EXPECT_EQ(windows.next(0, 0, 55ms), std::nullopt);
}

TEST(AdaptiveBitrateTests, CutsForLossBelowHalfOfTheBitrateBeforeTheDelay) {
  windows_t windows {20'000};
  windows.next(0, 0);
  for (int i = 0; i < 12; ++i) {
    windows.next(0, 0, 60ms);
  }
  ASSERT_EQ(windows.controller.bitrate(), 10'000);
  EXPECT_EQ(windows.next(20, 2, 60ms), 7'500);
}

namespace {
  // SS_FRAME_FEC_STATUS of a frame with 40 data and 8 parity packets
  std::string frame_status(int missing_before_highest, int received_data, int received_parity) {
    std::string payload(4, '\0');
    for (const int field : {0, 0, missing_before_highest, 40, 8, received_data, received_parity}) {
      payload += static_cast<char>(field >> 8);
      payload += static_cast<char>(field & 0xFF);
    }
    return payload + std::string(3, '\0');
  }

  // Bitrate after a second of ten frames in which the client sent the same report `reports` times
  std::optional<int> after_reports(const std::string &payload, int reports) {
    stream_t stream {20'000, {}};
    for (int i = 0; i < 10; ++i) {
      stream.on_frame_sent(40'000, 48);
    }
    for (int i = 0; i < reports; ++i) {
      stream.on_frame_status(payload);
    }
    return stream.update(clock::time_point {1s}, 20ms);
  }
}  // namespace

TEST(AdaptiveBitrateStreamTests, KeepsTheBitrateWithoutReports) {
  EXPECT_EQ(after_reports({}, 0), std::nullopt);
}

TEST(AdaptiveBitrateStreamTests, CutsForTwoFramesTheClientCouldNotRecover) {
  EXPECT_EQ(after_reports(frame_status(9, 32, 7), 1), std::nullopt);
  EXPECT_EQ(after_reports(frame_status(9, 32, 7), 2), 15'000);
}

TEST(AdaptiveBitrateStreamTests, DoesNotCountPacketsARecoveredFrameDidNotWaitFor) {
  // 8 of 48 had not arrived, but only 1 was skipped: 10 of 480 lost, not 80
  EXPECT_EQ(after_reports(frame_status(1, 39, 1), 10), std::nullopt);
}

TEST(AdaptiveBitrateStreamTests, CutsForHeavyLossInRecoveredFrames) {
  EXPECT_EQ(after_reports(frame_status(8, 32, 8), 10), 15'000);
}

TEST(AdaptiveBitrateStreamTests, IgnoresATruncatedReport) {
  EXPECT_EQ(after_reports(frame_status(9, 32, 7).substr(0, 17), 10), std::nullopt);
}

TEST(AdaptiveBitrateReplacementTests, IgnoresStepsBelowAQuarter) {
  replacements_t replacements {20'000};
  EXPECT_FALSE(replacements.allow({}, 20'000, 15'001));
  EXPECT_FALSE(replacements.allow({}, 16'000, 19'999));
}

TEST(AdaptiveBitrateReplacementTests, WaitsFiveSecondsToLowerAgain) {
  replacements_t replacements {20'000};
  EXPECT_TRUE(replacements.allow({}, 20'000, 15'000));
  EXPECT_FALSE(replacements.allow(clock::time_point {4999ms}, 15'000, 11'250));
  EXPECT_TRUE(replacements.allow(clock::time_point {5s}, 15'000, 11'250));
}

TEST(AdaptiveBitrateReplacementTests, WaitsThirtySecondsToRaise) {
  replacements_t replacements {20'000};
  EXPECT_TRUE(replacements.allow({}, 20'000, 15'000));
  EXPECT_FALSE(replacements.allow(clock::time_point {29'999ms}, 15'000, 20'000));
  EXPECT_TRUE(replacements.allow(clock::time_point {30s}, 15'000, 20'000));
}

TEST(AdaptiveBitrateReplacementTests, TakesASmallStepToTheCeilingAtTheUsualRate) {
  replacements_t replacements {20'000};
  EXPECT_TRUE(replacements.allow({}, 20'000, 15'000));
  EXPECT_TRUE(replacements.allow(clock::time_point {30s}, 15'000, 18'750));
  EXPECT_FALSE(replacements.allow(clock::time_point {59'999ms}, 18'750, 20'000));
  EXPECT_TRUE(replacements.allow(clock::time_point {60s}, 18'750, 20'000));
}

TEST(AdaptiveBitrateReplacementTests, IgnoresASmallStepDownFromTheCeiling) {
  replacements_t replacements {20'000};
  EXPECT_FALSE(replacements.allow({}, 20'000, 18'000));
}
