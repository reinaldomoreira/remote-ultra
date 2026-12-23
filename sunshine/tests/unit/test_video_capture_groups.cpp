/**
 * @file tests/unit/test_video_capture_groups.cpp
 * @brief Regressions for capture groups with mixed encoder backends.
 */
// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// local includes
#include <src/config.h>
#include <src/globals.h>
#include <src/video.h>
#include <src/video_capture_groups.h>

namespace {
  /**
   * @brief Capture context whose backend identity and pending frames must stay isolated.
   */
  struct capture_context_t {
    int backend = 0;  ///< Identity assigned by the capture backend.
    std::vector<int> pending_frames;  ///< Frames waiting only for this group's clients.
  };

  /**
   * @brief Exercise software-first and hardware-first session arrival orders.
   */
  class CaptureGroupOrderTest: public BaseTest, public testing::WithParamInterface<bool> {};
}  // namespace

/**
 * @brief Sessions on different backends never inherit the first session's capture context.
 */
TEST_P(CaptureGroupOrderTest, SeparatesBackendsAndRetainsOtherClientsAfterOneLeaves) {
  int starts = 0;
  int stops = 0;
  video::capture_group_pool_t<capture_context_t> groups {
    [&starts](auto &) {
      ++starts;
      return 0;
    },
    [&stops](auto &) {
      ++stops;
    },
  };
  video::encoder_t hardware {};
  video::encoder_t software {};
  const auto *first_encoder = GetParam() ? &software : &hardware;
  const auto *second_encoder = GetParam() ? &hardware : &software;
  auto first = groups.ref(first_encoder);
  auto second = groups.ref(second_encoder);
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  EXPECT_NE(first.get(), second.get());
  first->backend = 1;
  second->backend = 2;
  first->pending_frames.push_back(10);
  second->pending_frames.push_back(20);

  auto same_backend = groups.ref(first_encoder);
  EXPECT_EQ(same_backend.get(), first.get());
  EXPECT_EQ(starts, 2);
  first = {};
  EXPECT_EQ(stops, 0);
  EXPECT_EQ(same_backend->pending_frames, std::vector<int> {10});
  same_backend = {};
  EXPECT_EQ(stops, 1);
  EXPECT_EQ(second->backend, 2);
  EXPECT_EQ(second->pending_frames, std::vector<int> {20});
  second = {};
  EXPECT_EQ(stops, 2);
  auto restarted = groups.ref(first_encoder);
  EXPECT_EQ(starts, 3);
  EXPECT_TRUE(restarted->pending_frames.empty());
  EXPECT_EQ(restarted->backend, 0);
  EXPECT_FALSE(groups.ref(nullptr));
}

INSTANTIATE_TEST_SUITE_P(SessionArrivalOrder, CaptureGroupOrderTest, testing::Bool());

/**
 * @brief A monitor request reaches every active group after its raw event has been consumed.
 */
TEST(VideoCaptureMonitorTest, BroadcastsRequestsAndResetsBetweenStreamEpochs) {
  video::display_switch_state_t state;
  auto mailbox = std::make_shared<safe::mail_raw_t>();
  auto request = mailbox->event<int>("monitor");
  state.start_worker();
  state.start_worker();
  request->raise(2);
  const auto hardware = state.poll(request);
  const auto software = state.poll(request);
  ASSERT_TRUE(hardware.index);
  EXPECT_EQ(*hardware.index, 2);
  EXPECT_EQ(software.index, hardware.index);
  EXPECT_EQ(software.generation, hardware.generation);
  EXPECT_FALSE(request->peek());
  request->raise(0);
  EXPECT_GT(state.poll(request).generation, software.generation);
  state.start_worker();
  EXPECT_EQ(state.poll(request).index, 0);
  state.stop_worker();
  state.stop_worker();
  state.stop_worker();
  state.start_worker();
  EXPECT_FALSE(state.poll(request).index);
  state.stop_worker();
}

/**
 * @brief A capture reinit preserves the selected output when display ordering changes.
 */
TEST(VideoCaptureMonitorTest, EachWorkerAppliesARequestOnlyOnce) {
  video::display_switch_state_t state;
  auto mailbox = std::make_shared<safe::mail_raw_t>();
  auto request = mailbox->event<int>("monitor");
  state.start_worker();
  state.start_worker();
  std::uint64_t hardware_generation = 0;
  std::uint64_t software_generation = 0;
  int hardware_index = 0;
  int software_index = 0;
  state.poll(request).apply(hardware_index, 2, hardware_generation);
  EXPECT_EQ(hardware_index, 0);

  request->raise(1);
  state.poll(request).apply(hardware_index, 2, hardware_generation);
  ASSERT_EQ(hardware_index, 1);
  state.poll(request).apply(software_index, 0, software_generation);
  EXPECT_EQ(software_generation, 0);
  state.poll(request).apply(software_index, 2, software_generation);
  ASSERT_EQ(software_index, 1);
  EXPECT_EQ(software_generation, hardware_generation);

  // The selected output moved from position 1 to position 0 in the refreshed list.
  hardware_index = 0;
  state.poll(request).apply(hardware_index, 2, hardware_generation);
  EXPECT_EQ(hardware_index, 0);
  EXPECT_EQ(software_index, 1);

  request->raise(4);
  state.poll(request).apply(hardware_index, 2, hardware_generation);
  EXPECT_EQ(hardware_index, 1);
  EXPECT_GT(hardware_generation, software_generation);
  state.stop_worker();
  state.stop_worker();
}

/**
 * @brief Failed capture startup destroys its context and permits a fresh retry.
 */
TEST(VideoCaptureGroupTest, CleansUpFailedStartupBeforeRetry) {
  /**
   * @brief Track resources owned by a capture worker during startup and shutdown.
   */
  struct context_t {
    std::shared_ptr<int> lifetime;  ///< Resource whose lifetime follows the capture context.
  };

  auto resource = std::make_shared<int>(1);
  int starts = 0;
  int stops = 0;
  video::capture_group_pool_t<context_t> groups {
    [&resource, &starts](auto &context) {
      context.lifetime = resource;
      return ++starts == 1 ? -1 : 0;
    },
    [&stops](auto &) {
      ++stops;
    },
  };
  video::encoder_t encoder {};
  EXPECT_FALSE(groups.ref(&encoder));
  EXPECT_EQ(resource.use_count(), 1);
  EXPECT_EQ(stops, 0);
  auto retry = groups.ref(&encoder);
  ASSERT_TRUE(retry);
  EXPECT_EQ(resource.use_count(), 2);
  retry = {};
  EXPECT_EQ(stops, 1);
  EXPECT_EQ(resource.use_count(), 1);
}

/**
 * @brief Streams of one encoder share a worker only when they capture the same monitor.
 */
TEST(VideoCaptureGroupTest, SeparatesMonitorsOfTheSameEncoder) {
  int starts = 0;
  int stops = 0;
  video::capture_group_pool_t<capture_context_t> groups {
    [&starts](auto &) {
      ++starts;
      return 0;
    },
    [&stops](auto &) {
      ++stops;
    },
  };
  video::encoder_t encoder {};
  auto unpinned = groups.ref(&encoder);
  auto left = groups.ref(&encoder, 1);
  auto right = groups.ref(&encoder, 2);
  auto left_again = groups.ref(&encoder, 1);
  EXPECT_EQ(starts, 3);
  EXPECT_NE(left.get(), right.get());
  EXPECT_NE(left.get(), unpinned.get());
  EXPECT_EQ(left.get(), left_again.get());

  left = {};
  EXPECT_EQ(stops, 0);
  left_again = {};
  EXPECT_EQ(stops, 1);
}

/**
 * @brief A pinned worker, which holds no switch event, never sees a monitor switch.
 */
TEST(VideoCaptureMonitorTest, PinnedWorkerIgnoresSwitches) {
  video::display_switch_state_t state;
  auto mailbox = std::make_shared<safe::mail_raw_t>();
  auto request = mailbox->event<int>("monitor");
  state.start_worker();
  request->raise(1);

  EXPECT_FALSE(state.poll(nullptr).index);
  EXPECT_TRUE(request->peek());
  ASSERT_EQ(state.poll(request).index, 1);

  std::uint64_t applied_generation = 0;
  int display_index = 0;
  const auto pinned = state.poll(nullptr);
  pinned.apply(display_index, 1, applied_generation);
  EXPECT_EQ(display_index, 0);
  EXPECT_EQ(pinned.generation, applied_generation);
  state.stop_worker();
}


namespace {
  /**
   * @brief Two monitors that tests can unplug, rename and open.
   */
  class CaptureDisplaysTest: public BaseTest {
  protected:
    void SetUp() override {
      BaseTest::SetUp();
      configured_output_ = config::video.output_name;
      config::video.output_name.clear();
    }

    void TearDown() override {
      config::video.output_name = configured_output_;
      BaseTest::TearDown();
    }

    /**
     * @brief Place of a new session, which it holds while it streams.
     */
    video::capture_group_t join(const std::string &output_name) {
      return video::select_capture_group(claims, &encoder, platf::mem_type_e::system, output_name, source);
    }

    /**
     * @brief Refresh and select the display of a worker, as its thread does.
     *
     * @return Display the worker captures, or "none" while other workers hold every one.
     */
    std::string run_worker(int worker, std::vector<std::string> &names, int &index, std::optional<int> hotkey = {}) {
      std::uint64_t applied = 0;
      const video::display_switch_state_t::request_t request {hotkey ? 1u : 0u, hotkey};
      stays_on = video::update_display(claims, &encoder, platf::mem_type_e::system, worker, request, names, index, applied, source);
      return index < 0 ? "none" : names[index];
    }

    video::encoder_t encoder {};
    video::display_claims_t claims;
    std::map<std::string, std::string> outputs {{"id-1", "D1"}, {"id-2", "D2"}};
    std::vector<std::string> available {"D1", "D2"};
    std::vector<std::string> opened;
    std::chrono::steady_clock::time_point now;  ///< Time that passes only when a test says so.
    std::string stays_on;  ///< Monitor the last worker that ran must stay on.
    video::display_source_t source {
      [this](const std::string &id) {
        const auto output = outputs.find(id);
        return output == outputs.end() ? std::string {} : output->second;
      },
      [this](platf::mem_type_e) {
        return available;
      },
      [this](const platf::mem_type_e &, const std::string &name, const video::config_t &) {
        opened.push_back(name);
        return std::shared_ptr<platf::display_t> {};
      },
      [this]() {
        return now;
      },
    };

  private:
    std::string configured_output_;
  };
}  // namespace

TEST_F(CaptureDisplaysTest, UnpinnedSessionStartsOnTheConfiguredMonitorOrTheFirstOne) {
  std::vector<std::string> names;
  int index = -1;
  EXPECT_EQ(run_worker(join("").worker, names, index), "D1");

  config::video.output_name = "id-2";
  names.clear();
  index = -1;
  EXPECT_EQ(run_worker(join("").worker, names, index), "D2");
}

TEST_F(CaptureDisplaysTest, UnpinnedSessionSharesThePinnedWorkerOfTheConfiguredMonitor) {
  config::video.output_name = "id-2";
  const auto pinned = join("id-2");
  const auto desktop = join("");
  EXPECT_EQ(desktop.worker, pinned.worker);
  EXPECT_FALSE(desktop.monitor);
}

TEST_F(CaptureDisplaysTest, EachPinnedMonitorGetsItsOwnWorker) {
  const auto first = join("id-1");
  const auto second = join("id-2");
  EXPECT_NE(first.worker, second.worker);
  EXPECT_EQ(join("id-1").worker, first.worker);
  EXPECT_EQ(join("").worker, first.worker);
}

TEST_F(CaptureDisplaysTest, PinnedMonitorThatDisappearsIsWaitedFor) {
  std::vector<std::string> names;
  int index = -1;
  const auto pinned = join("id-1");
  ASSERT_EQ(run_worker(pinned.worker, names, index), "D1");

  outputs.erase("id-1");
  available = {"D2"};
  EXPECT_EQ(run_worker(pinned.worker, names, index), "");
  EXPECT_EQ(stays_on, "id-1");
  EXPECT_EQ(join("id-1").worker, pinned.worker);

  outputs["id-1"] = "D7";
  available = {"D2", "D7"};
  EXPECT_EQ(run_worker(pinned.worker, names, index), "D7");
}

TEST_F(CaptureDisplaysTest, MonitorSharedWithAnEarlierUnpinnedSessionIsWaitedFor) {
  std::vector<std::string> names;
  int index = -1;
  const auto desktop = join("");
  ASSERT_EQ(run_worker(desktop.worker, names, index), "D1");
  const auto pinned = join("id-1");
  ASSERT_EQ(pinned.worker, desktop.worker);

  outputs.erase("id-1");
  available = {"D2"};
  EXPECT_EQ(run_worker(desktop.worker, names, index), "");
  EXPECT_EQ(stays_on, "id-1");
}

TEST_F(CaptureDisplaysTest, UnpinnedSessionMovesOnWhenTheMonitorDisappearsAfterThePinnedOneLeft) {
  auto pinned = join("id-1");
  const auto desktop = join("");
  ASSERT_EQ(desktop.worker, pinned.worker);
  std::vector<std::string> names;
  int index = -1;
  ASSERT_EQ(run_worker(desktop.worker, names, index), "D1");

  pinned = {};
  outputs.erase("id-1");
  available = {"D2"};
  EXPECT_EQ(run_worker(desktop.worker, names, index), "D2");
  EXPECT_EQ(stays_on, "");
}

TEST_F(CaptureDisplaysTest, UnpinnedSessionMovesOnWhenThePinnedOneLeavesWhileTheMonitorIsMissing) {
  const auto desktop = join("");
  std::vector<std::string> names;
  int index = -1;
  ASSERT_EQ(run_worker(desktop.worker, names, index), "D1");
  auto pinned = join("id-1");
  ASSERT_EQ(pinned.worker, desktop.worker);
  outputs.erase("id-1");
  available = {"D2"};
  ASSERT_EQ(run_worker(desktop.worker, names, index), "");

  pinned = {};
  EXPECT_EQ(run_worker(desktop.worker, names, index), "D2");
}

TEST_F(CaptureDisplaysTest, SwitchesWorkAgainWhenThePinnedSessionLeaves) {
  auto pinned = join("id-1");
  const auto desktop = join("");
  std::vector<std::string> names;
  int index = -1;
  ASSERT_EQ(run_worker(desktop.worker, names, index, 1), "D1");

  pinned = {};
  EXPECT_EQ(run_worker(desktop.worker, names, index, 1), "D2");
}

TEST_F(CaptureDisplaysTest, MonitorIsKeptWhileAnotherSessionAskedForIt) {
  auto first = join("id-1");
  const auto second = join("id-1");
  first = {};
  EXPECT_EQ(claims.monitor(&encoder, second.worker), "id-1");
}

TEST_F(CaptureDisplaysTest, PinnedSessionGetsANewWorkerAfterTheFormerOneMovedOn) {
  auto pinned = join("id-1");
  const auto desktop = join("");
  std::vector<std::string> names;
  int index = -1;
  pinned = {};
  ASSERT_EQ(run_worker(desktop.worker, names, index, 1), "D2");

  pinned = join("id-1");
  EXPECT_NE(pinned.worker, desktop.worker);
  EXPECT_EQ(run_worker(desktop.worker, names, index, 0), "D2");
}

TEST_F(CaptureDisplaysTest, SelectionIsRepeatedWhenASessionJoinsDuringTheRefresh) {
  const auto desktop = join("");
  std::vector<std::string> names;
  int index = -1;
  ASSERT_EQ(run_worker(desktop.worker, names, index), "D1");
  std::uint64_t applied = 0;
  const auto pinned = join("id-1");
  EXPECT_FALSE(claims.select(&encoder, desktop.worker, "", {1, 1}, names, index, applied, now));
  EXPECT_EQ(index, 0);
  EXPECT_EQ(applied, 0);
}

#if defined(_WIN32) || defined(__APPLE__)
TEST_F(CaptureDisplaysTest, PinnedSessionSharesAnUnpinnedWorkerThatIsStillStarting) {
  const auto desktop = join("");
  EXPECT_EQ(join("id-1").worker, desktop.worker);
}
#endif

TEST_F(CaptureDisplaysTest, PinnedMonitorGetsItsOwnWorkerWhileTheUnpinnedOneShowsAnother) {
  std::vector<std::string> names;
  int index = -1;
  const auto desktop = join("");
  ASSERT_EQ(run_worker(desktop.worker, names, index, 1), "D2");
  EXPECT_NE(join("id-1").worker, desktop.worker);
  EXPECT_EQ(join("id-2").worker, desktop.worker);
}

TEST_F(CaptureDisplaysTest, UnpinnedSessionSharesThePinnedWorkerOfTheOnlyMonitorLeft) {
  const auto pinned = join("id-2");
  available = {"D2"};
  EXPECT_EQ(join("").worker, pinned.worker);
}

TEST_F(CaptureDisplaysTest, SwitchToAPinnedMonitorIsRefused) {
  std::vector<std::string> names;
  int index = -1;
  const auto pinned = join("id-2");
  const auto desktop = join("");
  EXPECT_EQ(run_worker(desktop.worker, names, index), "D1");
  EXPECT_EQ(run_worker(desktop.worker, names, index, 1), "D1");
}

TEST_F(CaptureDisplaysTest, UnpinnedWorkerThatLostItsMonitorAvoidsPinnedOnes) {
  available = {"D1", "D2", "D3"};
  std::vector<std::string> names;
  int index = -1;
  const auto pinned = join("id-2");
  const auto desktop = join("");
  ASSERT_EQ(run_worker(desktop.worker, names, index), "D1");
  available = {"D2", "D3"};
  EXPECT_EQ(run_worker(desktop.worker, names, index), "D3");
}

#ifdef _WIN32
TEST_F(CaptureDisplaysTest, UnpinnedWorkerKeepsItsDisplayWhenItIsMissingForAMoment) {
  config::video.output_name = "id-2";
  std::vector<std::string> names;
  int index = -1;
  available = {"D1", "D2", "D3"};
  const auto desktop = join("");
  ASSERT_EQ(run_worker(desktop.worker, names, index), "D2");
  outputs["id-3"] = "D3";
  const auto pinned = join("id-3");
  config::video.output_name.clear();

  available = {"D3"};
  ASSERT_EQ(run_worker(desktop.worker, names, index), "none");
  now += video::display_claims_t::MISSING_TIMEOUT / 2;
  available = {"D1", "D2", "D3"};
  EXPECT_EQ(run_worker(desktop.worker, names, index), "D2");

  // A later loss gets the whole time again
  now += video::display_claims_t::MISSING_TIMEOUT;
  available = {"D3"};
  EXPECT_EQ(run_worker(desktop.worker, names, index), "none");
  EXPECT_FALSE(claims.ended(&encoder, desktop.worker));
}

TEST_F(CaptureDisplaysTest, UnpinnedWorkerWithoutADisplaySurvivesAnEmptyList) {
  std::vector<std::string> names;
  int index = -1;
  const auto pinned = join("id-2");
  const auto desktop = join("");
  ASSERT_EQ(run_worker(desktop.worker, names, index), "D1");
  available = {"D2"};
  ASSERT_EQ(run_worker(desktop.worker, names, index), "none");
  available.clear();
  EXPECT_EQ(run_worker(desktop.worker, names, index), "none");
}

TEST_F(CaptureDisplaysTest, MonitorSessionJoinsTheWorkerThatWaitsForItsDisplay) {
  std::vector<std::string> names;
  int index = -1;
  const auto pinned = join("id-2");
  const auto desktop = join("");
  ASSERT_EQ(run_worker(desktop.worker, names, index), "D1");
  available = {"D2"};
  ASSERT_EQ(run_worker(desktop.worker, names, index), "none");

  const auto joined = join("id-1");
  EXPECT_EQ(joined.worker, desktop.worker);
  now += video::display_claims_t::MISSING_TIMEOUT;
  EXPECT_EQ(run_worker(desktop.worker, names, index), "D1");
  EXPECT_FALSE(claims.ended(&encoder, desktop.worker));
}

TEST_F(CaptureDisplaysTest, UnpinnedWorkerWithoutAFreeDisplayEndsAndItsSessionsJoinTheOneLeft) {
  std::vector<std::string> names;
  int index = -1;
  const auto pinned = join("id-2");
  const auto desktop = join("");
  ASSERT_EQ(run_worker(desktop.worker, names, index), "D1");
  available = {"D2"};
  EXPECT_EQ(run_worker(desktop.worker, names, index), "none");
  EXPECT_FALSE(claims.ended(&encoder, desktop.worker));
  now += video::display_claims_t::MISSING_TIMEOUT;
  EXPECT_EQ(run_worker(desktop.worker, names, index), "none");
  EXPECT_TRUE(claims.ended(&encoder, desktop.worker));
  EXPECT_EQ(join("").worker, pinned.worker);
}
#endif

TEST_F(CaptureDisplaysTest, OtherEncodersNeverShareAWorker) {
  video::encoder_t other {};
  const auto pinned = join("id-2");
  available = {"D2"};
  const auto group = video::select_capture_group(claims, &other, platf::mem_type_e::system, "", source);
  EXPECT_TRUE(claims.find(&other, ""));
  EXPECT_EQ(claims.monitor(&other, group.worker), "");
}

TEST_F(CaptureDisplaysTest, SwitchesAreFollowedOnlyWhileListening) {
  video::display_switch_state_t state;
  auto mailbox = std::make_shared<safe::mail_raw_t>();
  video::display_switch_listener_t pinned {state, mailbox};
  {
    video::display_switch_listener_t desktop {state, mailbox};
    desktop.listen();
    mailbox->event<int>(mail::switch_display)->raise(1);
    EXPECT_FALSE(pinned.poll().index);
    EXPECT_EQ(desktop.poll().index, 1);
  }
  // No listener is left, so the old switch is forgotten
  pinned.listen();
  EXPECT_FALSE(pinned.poll().index);
}

TEST_F(CaptureDisplaysTest, StoppedGroupReleasesItsMonitor) {
  video::capture_group_pool_t<capture_context_t> groups {
    [](auto &) {
      return 0;
    },
    [](auto &) {
    },
    &claims,
  };
  const auto group = join("id-2");
  auto worker = groups.ref(&encoder, group.worker);
  EXPECT_TRUE(claims.held_by_pinned("D2"));
  worker = {};
  EXPECT_FALSE(claims.held_by_pinned("D2"));
}

TEST_F(CaptureDisplaysTest, PinnedWorkerFollowsItsMonitorToANewDisplayName) {
  std::vector<std::string> names;
  int index = -1;
  const auto pinned = join("id-2");
  EXPECT_EQ(run_worker(pinned.worker, names, index), "D2");
  outputs["id-2"] = "D5";
  available = {"D1", "D5"};
  EXPECT_EQ(run_worker(pinned.worker, names, index), "D5");
}

TEST_F(CaptureDisplaysTest, MissingPinnedMonitorNeverOpensAnotherDisplay) {
  std::vector<std::string> names;
  int index = -1;
  video::config_t config {};
  config.output_name = "id-2";
  outputs.erase("id-2");
  available = {"D1"};

  const auto pinned = join("id-2");
  EXPECT_FALSE(video::open_display(platf::mem_type_e::system, run_worker(pinned.worker, names, index), config, source));
  EXPECT_TRUE(opened.empty());

  config.output_name.clear();
  video::open_display(platf::mem_type_e::system, "", config, source);
  EXPECT_EQ(opened, std::vector<std::string> {""});
}
