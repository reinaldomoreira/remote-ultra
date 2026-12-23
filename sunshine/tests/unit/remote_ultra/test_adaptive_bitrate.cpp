/**
 * @file tests/unit/remote_ultra/test_adaptive_bitrate.cpp
 * @brief Tests for the adaptive bitrate controller, most of them on a simulated link.
 */

// test includes, without tests_common.h so that this file and the controller also build alone
#include <lizardbyte/common/testing.h>

// standard includes
#include <algorithm>
#include <deque>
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
  constexpr std::size_t REPORT_DELAY = 18;  // frames

  /**
   * @brief A 60 FPS stream with 20% FEC over a link with a rate limit, a queue and random loss.
   *
   * Its round trip time is smoothed as ENet does, with ten pings per second. Its client asks for repairs as
   * moonlight-common-c does: for a keyframe once per loss, or, with reference frame invalidation, with every frame until
   * the repaired one arrives.
   */
  struct link_t {
    /**
     * @brief Start the stream.
     *
     * @param ceiling Bitrate of the client in kbps.
     * @param replaced Whether the encoder has to be replaced to change its bitrate.
     */
    explicit link_t(int ceiling, bool replaced = false):
        controller {ceiling, now},
        replacements {ceiling},
        replaced {replaced},
        encoder_bitrate {ceiling} {}

    void run(std::chrono::milliseconds duration) {
      lowest = highest = controller.bitrate();
      frames = lost_frames = 0;
      for (int frame = 0; frame < duration.count() * FPS / 1000; ++frame) {
        now += std::chrono::duration_cast<clock::duration>(1s) / FPS;
        send_frame();
        if (frame % (FPS / 10) == 0) {
          rtt += (path_ms + queue * 8 / capacity - rtt) / 8;
          stats.rtt = std::chrono::milliseconds {static_cast<int>(rtt)};
        }
        // Reports reach the host after a while, with a queue on the way
        reports.push_back(stats);
        stats_t known = stats;
        const auto &reported = reports[reports.size() > REPORT_DELAY ? reports.size() - 1 - REPORT_DELAY : 0];
        known.packets_lost = reported.packets_lost;
        known.packets_reported = reported.packets_reported;
        known.frames_lost = reported.frames_lost;
        controller.update(now, known);
        if (!replaced || replacements.allow(now, encoder_bitrate, controller.bitrate())) {
          encoder_bitrate = controller.bitrate();
        }
        lowest = std::min(lowest, controller.bitrate());
        highest = std::max(highest, controller.bitrate());
      }
    }

    // Rate on the wire at the current bitrate in kbps, FEC included
    double wire_rate() const {
      return encoder_bitrate * use * 1.2;
    }

    double lost_share() const {
      return static_cast<double>(lost_frames) / frames;
    }

    double capacity = 100'000;  // kbps
    double loss = 0;
    double use = 1;  // share of the bitrate the encoder needs
    double queue_ms = 200;
    double path_ms = 20;  // round trip without a queue
    bool invalidates = false;  // the client uses reference frame invalidation
    bool throttles_reports = false;  // ENet drops the reports once the queue stays long
    bool lose_next_frame = false;
    std::mt19937 rng {1};

    int lowest = 0;
    int highest = 0;
    int frames = 0;
    int lost_frames = 0;
    clock::time_point now {};
    controller_t controller;

  private:
    void send_frame() {
      queue = std::max(0.0, queue - capacity * 1000 / 8 / FPS);

      const int bytes = static_cast<int>(encoder_bitrate * use * 1000 / 8 / FPS);
      const int data = bytes / PACKET_BYTES + 1;
      const int parity = std::max(2, (data * 20 + 99) / 100);
      int received = 0;
      const bool lose = std::exchange(lose_next_frame, false);
      for (int packet = 0; packet < data + parity; ++packet) {
        // Four packets short of recovery
        const bool dropped = rng() < loss * 4294967296.0 || (lose && packet < parity + 4);
        if (!dropped && queue * 8 / capacity <= queue_ms) {
          queue += PACKET_BYTES;
          ++received;
        }
      }

      ++frames;
      ++stats.frames_sent;
      lost_frames += received < data;
      stats.encoded_bytes += bytes;
      stats.packets_sent += data + parity;
      // A client reports nothing about a frame it never saw
      long_queue = queue * 8 / capacity > queue_ms / 2 ? long_queue + 1 : 0;
      if (received && !(throttles_reports && long_queue > FPS / 4)) {
        stats.packets_lost += data + parity - received;
        stats.packets_reported += received < data + parity ? data + parity : 0;
        stats.frames_lost += received < data;
      }

      while (!repairs.empty() && repairs.front() <= now) {
        repairs.pop_front();
        ++(invalidates ? stats.invalidations : stats.keyframe_requests);
        repair_next = true;
      }
      const auto path = ms(path_ms / 2);
      arrivals.push_back({now + path + ms(queue * 8 / capacity), received < data, std::exchange(repair_next, false)});
      while (arrivals.front().at <= now) {
        const auto frame = arrivals.front();
        arrivals.pop_front();
        waiting = frame.lost || (waiting && !frame.repaired);
        asked = asked && !frame.lost;
        dropped_in_a_row = waiting ? dropped_in_a_row + 1 : 0;
        if (invalidates ? waiting : waiting && ((!frame.lost && !asked) || dropped_in_a_row % 120 == 0)) {
          repairs.push_back(now + path);
          asked = true;
        }
      }
    }

    static clock::duration ms(double value) {
      return std::chrono::duration_cast<clock::duration>(std::chrono::duration<double, std::milli> {value});
    }

    struct arrival_t {
      clock::time_point at;
      bool lost;
      bool repaired;
    };

    std::deque<arrival_t> arrivals;
    std::deque<clock::time_point> repairs;  // when each request reaches the host
    bool repair_next = false;
    bool waiting = false;
    bool asked = false;
    int dropped_in_a_row = 0;
    int long_queue = 0;  // frames

    replacements_t replacements;
    bool replaced;
    int encoder_bitrate;
    double queue = 0;
    double rtt = 20;
    stats_t stats {};
    std::vector<stats_t> reports;
  };

  /**
   * @brief Feeds the controller one hand-made window per second, after the time it takes a cut to settle.
   */
  struct windows_t {
    explicit windows_t(int ceiling):
        controller {ceiling, now} {}

    std::optional<int> next(int packets_lost, int frames_lost, std::chrono::milliseconds rtt = 20ms) {
      if (cut) {
        now += 700ms;
        controller.update(now, stats);
      }
      now += 1s;
      const int before = controller.bitrate();
      stats.encoded_bytes += controller.bitrate() * 1000 / 8;
      stats.packets_sent += 1000;
      stats.packets_lost += packets_lost;
      stats.packets_reported += packets_lost ? 1000 : 0;
      stats.frames_lost += frames_lost;
      stats.rtt = rtt;
      const auto bitrate = controller.update(now, stats);
      cut = bitrate && *bitrate < before;
      return bitrate;
    }

    clock::time_point now {};
    bool cut = false;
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

TEST(AdaptiveBitrateTests, SettlesNearWhatADroppedLinkCarries) {
  for (const bool replaced : {false, true}) {
    link_t link {40'000, replaced};
    link.capacity = 60'000;
    link.run(10s);
    link.capacity = 10'000;
    link.run(5s);
    EXPECT_LE(link.lost_share(), 0.2) << replaced;
    for (int second = 5; second < 25; ++second) {
      link.run(1s);
      EXPECT_GE(link.wire_rate(), 7'000) << replaced << ' ' << second;
      EXPECT_LE(link.wire_rate(), 12'000) << replaced << ' ' << second;
    }
  }
}

TEST(AdaptiveBitrateTests, LosesFewFramesOnALinkThatStaysSlow) {
  for (const bool replaced : {false, true}) {
    link_t link {40'000, replaced};
    link.capacity = 10'000;
    link.run(5s);
    link.run(120s);
    EXPECT_LE(link.lost_share(), 0.02) << replaced;
  }
}

TEST(AdaptiveBitrateTests, LosesFewFramesOnALinkThatVaries) {
  for (const bool replaced : {false, true}) {
    link_t link {40'000, replaced};
    int lost = 0;
    for (int i = 0; i < 12; ++i) {
      link.capacity = i % 2 ? 14'000 : 25'000;
      link.run(10s);
      lost += link.lost_frames;
    }
    EXPECT_LE(lost, 120 * FPS * 0.08) << replaced;
  }
}

TEST(AdaptiveBitrateTests, RecoversSoonAfterTheLink) {
  for (const bool replaced : {false, true}) {
    link_t link {40'000, replaced};
    link.capacity = 10'000;
    link.run(30s);
    ASSERT_LT(link.controller.bitrate(), 12'000);
    link.capacity = 60'000;
    link.run(18s);
    EXPECT_EQ(link.controller.bitrate(), 40'000) << replaced;
  }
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

TEST(AdaptiveBitrateTests, DoesNotCutForAFrameLostNowAndThen) {
  for (const bool invalidates : {false, true}) {
    for (const double path_ms : {20.0, 67.0, 150.0}) {
      link_t link {20'000};
      link.invalidates = invalidates;
      link.path_ms = path_ms;
      link.run(5s);
      for (int i = 0; i < 20; ++i) {
        link.lose_next_frame = true;
        link.run(3s);
        EXPECT_EQ(link.lowest, 20'000) << invalidates << ' ' << path_ms;
      }
    }
  }
}

TEST(AdaptiveBitrateTests, SettlesWhenTheReportsOfTheClientGoMissing) {
  for (const bool invalidates : {false, true}) {
    for (const double path_ms : {20.0, 80.0}) {
      link_t link {40'000};
      link.invalidates = invalidates;
      link.path_ms = path_ms;
      link.throttles_reports = true;
      link.capacity = 60'000;
      link.run(10s);
      link.capacity = 10'000;
      // Without reports the first cuts are guesses
      link.run(8s);
      link.run(20s);
      EXPECT_LE(link.lost_share(), 0.02) << invalidates << ' ' << path_ms;
      EXPECT_GE(link.wire_rate(), 5'000) << invalidates << ' ' << path_ms;
    }
  }
}

TEST(AdaptiveBitrateTests, DoesNotTakeALinkThatWorsensInStepsForRandomLoss) {
  for (const double queue_ms : {5.0, 10.0, 20.0, 40.0}) {
    for (const int offset : {0, 300, 600}) {
      link_t link {20'000};
      link.queue_ms = queue_ms;
      link.run(std::chrono::milliseconds {5000 + offset});
      for (const int capacity : {17'000, 11'000, 7'000}) {
        link.capacity = capacity;
        link.run(1s);
      }
      link.run(7s);
      link.run(20s);
      EXPECT_LE(link.lost_share(), 0.05) << queue_ms << ' ' << offset;
    }
  }
}

TEST(AdaptiveBitrateTests, DoesNotReturnToTheFullBitrateWhenAFastLinkCollapsesInSteps) {
  for (const double queue_ms : {20.0, 40.0}) {
    for (const int offset : {0, 300, 600}) {
      link_t link {60'000};
      link.queue_ms = queue_ms;
      link.run(std::chrono::milliseconds {5000 + offset});
      for (const int capacity : {57'600, 14'400, 5'800}) {
        link.capacity = capacity;
        link.run(1s);
      }
      link.run(7s);
      link.run(20s);
      EXPECT_LE(link.lost_share(), 0.1) << queue_ms << ' ' << offset;
    }
  }
}

TEST(AdaptiveBitrateTests, RestoresTheBitrateWhenCutsDoNotReduceTheLoss) {
  link_t link {20'000};
  link.loss = 0.15;
  link.run(10s);
  EXPECT_LT(link.lowest, 20'000);
  link.run(50s);
  EXPECT_EQ(link.lowest, 20'000);
}

TEST(AdaptiveBitrateTests, KeepsIgnoringRandomLossThatVariesAtLowBitrates) {
  for (const int ceiling : {5'000, 10'000}) {
    for (const double loss : {0.12, 0.15}) {
      int cut = 0;
      for (unsigned seed = 1; seed <= 20; ++seed) {
        link_t link {ceiling};
        link.rng.seed(seed);
        link.path_ms = 10;  // too short to take missing reports for congestion
        link.loss = loss;
        link.run(15s);
        link.run(40s);
        cut += link.lowest < ceiling;
      }
      EXPECT_LE(cut, 1) << ceiling << ' ' << loss;
    }
  }
}

TEST(AdaptiveBitrateTests, StaysAtALowBitrateUnderRandomLossThatTakesMostFrames) {
  for (const int ceiling : {10'000, 20'000, 60'000}) {
    for (const double loss : {0.2, 0.3}) {
      link_t link {ceiling};
      link.path_ms = 10;
      link.loss = loss;
      link.run(10s);
      int changes = 0;
      int lost_frames = 0;
      for (int step = 0; step < 600; ++step) {
        const int before = link.controller.bitrate();
        link.run(100ms);
        changes += link.controller.bitrate() != before;
        lost_frames += link.lost_frames;
      }
      EXPECT_LE(changes, 12) << ceiling << ' ' << loss;
      EXPECT_LE(lost_frames, 60 * FPS * 0.3) << ceiling << ' ' << loss;
    }
  }
}

TEST(AdaptiveBitrateTests, NoticesASlowLinkWhileIgnoringRandomLoss) {
  for (const int ceiling : {10'000, 20'000, 60'000}) {
    link_t link {ceiling};
    link.path_ms = 10;
    link.queue_ms = 30;
    link.loss = 0.15;
    link.run(10s);
    ASSERT_EQ(link.controller.bitrate(), ceiling);
    link.capacity = link.wire_rate() * 0.8;
    link.run(40s);
    EXPECT_LE(link.lost_share(), 0.15) << ceiling;
  }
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
  const stats_t lossy {2'000'000, 1000, 20, 1000, 2, 60, 0, 0, 20ms};
  EXPECT_EQ(controller.update(clock::time_point {999ms}, lossy), std::nullopt);
  EXPECT_NE(controller.update(clock::time_point {1s}, lossy), std::nullopt);
}

TEST(AdaptiveBitrateTests, DoesNotWaitForTheSecondWhenTheLinkCollapses) {
  controller_t controller {20'000, {}};
  const stats_t collapse {750'000, 300, 200, 300, 5, 18, 0, 0, 20ms};
  EXPECT_EQ(controller.update(clock::time_point {299ms}, collapse), std::nullopt);
  EXPECT_NE(controller.update(clock::time_point {300ms}, collapse), std::nullopt);
}

TEST(AdaptiveBitrateTests, CutsEnoughToReplaceTheEncoder) {
  // The encoder sends more than its target, so a fifth less than that is close to the target
  controller_t controller {20'000, {}};
  EXPECT_EQ(controller.update(clock::time_point {1s}, {2'900'000, 1000, 20, 1000, 2, 60, 0, 0, 20ms}), 18'000);
}

TEST(AdaptiveBitrateTests, CutsFromTheRateThatWasSentAndNotFromTheTarget) {
  // The encoder stays at 20 Mbps while the target falls
  controller_t controller {20'000, {}};
  stats_t stats {2'500'000, 1000, 600, 1000, 40, 60, 0, 0, 20ms};
  EXPECT_EQ(controller.update(clock::time_point {1s}, stats), 7'200);
  for (int second = 2; second <= 6; ++second) {
    stats.encoded_bytes += 2'500'000;
    stats.packets_sent += 1000;
    stats.packets_lost += 600;
    stats.packets_reported += 1000;
    stats.frames_lost += 40;
    EXPECT_EQ(controller.update(clock::time_point {std::chrono::seconds {second}}, stats), std::nullopt);
  }
}

TEST(AdaptiveBitrateTests, IgnoresASingleLostFrame) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(20, 1), std::nullopt);
}

TEST(AdaptiveBitrateTests, CutsAFifthForTwoLostFrames) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(20, 2), 16'000);
}

TEST(AdaptiveBitrateTests, CutsForLossAboveTenPercent) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(100, 0), std::nullopt);
  EXPECT_EQ(windows.next(101, 0), 16'000);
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
  EXPECT_EQ(windows.next(0, 0, 60ms), 16'000);
}

TEST(AdaptiveBitrateTests, HoldsTwoSecondsAfterACut) {
  windows_t windows {20'000};
  EXPECT_EQ(windows.next(20, 2), 16'000);
  EXPECT_EQ(windows.next(20, 2), std::nullopt);
  EXPECT_EQ(windows.next(20, 2), 12'800);
}

TEST(AdaptiveBitrateTests, DoesNotTakeLossAfterCutsForDelayAsRandom) {
  windows_t windows {20'000};
  windows.next(0, 0);
  for (int i = 0; i < 6; ++i) {
    windows.next(0, 0, 60ms);
  }
  ASSERT_EQ(windows.controller.bitrate(), 12'800);
  windows.next(0, 0);
  windows.next(0, 0);
  EXPECT_EQ(windows.next(200, 10), 9'216);
}

TEST(AdaptiveBitrateTests, DoesNotTakeLossAsRandomWhenADelayCameBetweenTheCuts) {
  windows_t windows {20'000};
  windows.next(0, 0);
  EXPECT_EQ(windows.next(200, 10), 14'400);
  EXPECT_EQ(windows.next(200, 10, 60ms), 10'368);
  EXPECT_EQ(windows.next(200, 10), 7'464);
  EXPECT_EQ(windows.next(200, 10), 5'374);
}

TEST(AdaptiveBitrateTests, RaisesFasterOnceItIsPastTheLastLimit) {
  windows_t windows {40'000};
  EXPECT_EQ(windows.next(500, 30), 18'000);
  EXPECT_EQ(windows.next(0, 0), std::nullopt);
  EXPECT_EQ(windows.next(0, 0), std::nullopt);
  std::vector<int> path;
  for (int i = 0; i < 5; ++i) {
    path.push_back(windows.next(0, 0).value_or(0));
  }
  EXPECT_EQ(path, (std::vector {20'700, 23'804, 27'374, 35'586, 40'000}));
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
  EXPECT_EQ(path, (std::vector {16'000, 12'800, 10'240, 10'000, 11'500, 13'224, 17'191, 20'000}));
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
  EXPECT_EQ(windows.next(20, 2, 60ms), 8'000);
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
      stream.on_frame_sent(250'000, 48);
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
  EXPECT_EQ(after_reports(frame_status(9, 32, 7), 2), 16'000);
}

TEST(AdaptiveBitrateStreamTests, DoesNotCountPacketsARecoveredFrameDidNotWaitFor) {
  // 8 of 48 had not arrived, but only 1 was skipped: 10 of 480 lost, not 80
  EXPECT_EQ(after_reports(frame_status(1, 39, 1), 10), std::nullopt);
}

TEST(AdaptiveBitrateStreamTests, CutsForHeavyLossInRecoveredFrames) {
  EXPECT_EQ(after_reports(frame_status(8, 32, 8), 10), 15'000);
}

TEST(AdaptiveBitrateStreamTests, CutsWhenOnlyTheKeyframeRequestsOfTheClientArrive) {
  stream_t stream {20'000, {}};
  for (int i = 0; i < 20; ++i) {
    stream.on_frame_sent(41'666, 48);
  }
  for (int i = 0; i < 5; ++i) {
    stream.on_keyframe_request();
  }
  EXPECT_NEAR(stream.update(clock::time_point {333ms}, 20ms).value_or(0), 9'000, 20);
}

TEST(AdaptiveBitrateStreamTests, NeverTakesLossWithoutReportsAsRandom) {
  stream_t stream {20'000, {}};
  int bitrate = 20'000;
  for (int window = 1; window <= 20; ++window) {
    for (int i = 0; i < 10; ++i) {
      stream.on_frame_sent(bitrate * 25 / 2, 48);
      stream.on_keyframe_request();
    }
    const int next = stream.update(clock::time_point {std::chrono::seconds {window}}, 20ms).value_or(bitrate);
    EXPECT_LE(next, bitrate);
    bitrate = next;
  }
  EXPECT_EQ(bitrate, 2'000);
}

TEST(AdaptiveBitrateStreamTests, KeepsTheBitrateUnderRandomLossThatTakesSomeReports) {
  stream_t stream {20'000, {}};
  int bitrate = 20'000;
  for (int window = 1; window <= 40; ++window) {
    for (int i = 0; i < 60; ++i) {
      stream.on_frame_sent(bitrate * 25 / 12, 48);
      if (i % 4 == 0) {
        stream.on_keyframe_request();
      }
      if (i % 8 == 0) {
        stream.on_frame_status(frame_status(9, 32, 7));
      }
    }
    bitrate = stream.update(clock::time_point {window * 1500ms}, 20ms).value_or(bitrate);
    if (window > 10) {
      EXPECT_EQ(bitrate, 20'000) << window;
    }
  }
}

TEST(AdaptiveBitrateStreamTests, DoesNotTakeMissingReportsForCongestionWithoutRoomForAQueue) {
  stream_t stream {20'000, {}};
  for (int i = 0; i < 60; ++i) {
    stream.on_frame_sent(41'666, 48);
  }
  for (int i = 0; i < 10; ++i) {
    stream.on_keyframe_request();
  }
  EXPECT_EQ(stream.update(clock::time_point {1s}, 1ms), std::nullopt);
}

TEST(AdaptiveBitrateStreamTests, IgnoresTheRequestsOfADecoderThatFallsBehind) {
  stream_t stream {20'000, {}};
  for (int i = 0; i < 60; ++i) {
    stream.on_frame_sent(41'666, 48);
  }
  for (int i = 0; i < 4; ++i) {
    stream.on_keyframe_request();
  }
  EXPECT_EQ(stream.update(clock::time_point {1s}, 20ms), std::nullopt);
}

TEST(AdaptiveBitrateStreamTests, IgnoresATruncatedReport) {
  EXPECT_EQ(after_reports(frame_status(9, 32, 7).substr(0, 17), 10), std::nullopt);
}

TEST(AdaptiveBitrateReplacementTests, IgnoresStepsBelowATenth) {
  replacements_t replacements {20'000};
  EXPECT_FALSE(replacements.allow({}, 20'000, 18'001));
  EXPECT_FALSE(replacements.allow({}, 16'000, 17'599));
}

TEST(AdaptiveBitrateReplacementTests, WaitsHalfASecondToLowerAgain) {
  replacements_t replacements {20'000};
  EXPECT_TRUE(replacements.allow({}, 20'000, 15'000));
  EXPECT_FALSE(replacements.allow(clock::time_point {499ms}, 15'000, 11'250));
  EXPECT_TRUE(replacements.allow(clock::time_point {500ms}, 15'000, 11'250));
}

TEST(AdaptiveBitrateReplacementTests, WaitsASecondToRaise) {
  replacements_t replacements {20'000};
  EXPECT_TRUE(replacements.allow({}, 20'000, 15'000));
  EXPECT_FALSE(replacements.allow(clock::time_point {999ms}, 15'000, 20'000));
  EXPECT_TRUE(replacements.allow(clock::time_point {1s}, 15'000, 20'000));
}

TEST(AdaptiveBitrateReplacementTests, TakesASmallStepToTheCeilingAtTheUsualRate) {
  replacements_t replacements {20'000};
  EXPECT_TRUE(replacements.allow({}, 20'000, 15'000));
  EXPECT_TRUE(replacements.allow(clock::time_point {1s}, 15'000, 19'000));
  EXPECT_FALSE(replacements.allow(clock::time_point {1999ms}, 19'000, 20'000));
  EXPECT_TRUE(replacements.allow(clock::time_point {2s}, 19'000, 20'000));
}

TEST(AdaptiveBitrateReplacementTests, WaitsFiveSecondsAfterAFailure) {
  replacements_t replacements {20'000};
  EXPECT_TRUE(replacements.allow({}, 20'000, 15'000));
  replacements.failed(clock::time_point {100ms});
  EXPECT_FALSE(replacements.allow(clock::time_point {5099ms}, 20'000, 15'000));
  EXPECT_TRUE(replacements.allow(clock::time_point {5100ms}, 20'000, 15'000));
}

TEST(AdaptiveBitrateReplacementTests, WaitsAsLongAsToldAfterAFailure) {
  replacements_t replacements {20'000};
  replacements.failed({}, 1min);
  EXPECT_FALSE(replacements.allow(clock::time_point {59'999ms}, 20'000, 15'000));
  EXPECT_TRUE(replacements.allow(clock::time_point {60'000ms}, 20'000, 15'000));
}

TEST(AdaptiveBitrateReplacementTests, IgnoresASmallStepDownFromTheCeiling) {
  replacements_t replacements {20'000};
  EXPECT_FALSE(replacements.allow({}, 20'000, 19'000));
}
