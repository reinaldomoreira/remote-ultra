/**
 * @file tests/unit/remote_ultra/test_virtual_display_kwin.cpp
 * @brief Test src/remote_ultra/linux/virtual_display_kwin.*.
 */
#ifdef SUNSHINE_BUILD_KWIN

  // test includes
  #include "../../tests_common.h"

  // standard includes
  #include <algorithm>
  #include <chrono>
  #include <cstdio>
  #include <cstdlib>
  #include <format>
  #include <memory>
  #include <string>
  #include <utility>
  #include <vector>

  // lib includes
  #include <nlohmann/json.hpp>

  // local includes
  #include <src/config.h>
  #include <src/platform/common.h>
  #include <src/remote_ultra/linux/virtual_display_kwin.h>

namespace {
  using namespace remote_ultra::virtual_display;
  using namespace remote_ultra::virtual_display::kwin;

  constexpr auto MONITORS = R"({
    "features": 1,
    "outputs": [
      {"connected": true, "enabled": true, "name": "DP-1", "modes": [
        {"id": "1", "name": "2560x1440@60", "refreshRate": 59.951, "size": {"height": 1440, "width": 2560}}
      ]},
      {"connected": false, "enabled": false, "name": "HDMI-A-1", "modes": []},
      {"connected": true, "enabled": true, "name": "Virtual-remote-ultra-0000000000000001", "modes": [
        {"id": "4", "name": "1920x1080@60", "refreshRate": 60, "size": {"height": 1080, "width": 1920}},
        {"id": "5", "name": "1920x1080@120", "refreshRate": 119.982, "size": {"height": 1080, "width": 1920}},
        {"id": "6", "name": "1280x720@144", "refreshRate": 144, "size": {"height": 720, "width": 1280}}
      ]}
    ]
  })";

  request_t make_request(const int width, const int height, const int refresh_mhz, const std::uint64_t id = 1) {
    return {.id = id, .width = width, .height = height, .refresh_mhz = refresh_mhz, .hdr = false, .primary = true};
  }
}  // namespace

TEST(VirtualDisplayKwinTests, OutputNameIsStableForAnId) {
  EXPECT_EQ(output_name(0xABC), "Virtual-remote-ultra-0000000000000abc");
}

TEST(VirtualDisplayKwinTests, OnlyOutputsOfThisBackendAreOurs) {
  EXPECT_TRUE(is_ours(output_name(1)));
  EXPECT_FALSE(is_ours("DP-1"));
  EXPECT_FALSE(is_ours("Virtual-0"));
  EXPECT_FALSE(is_ours(""));
}

class VirtualMonitorCaptureTest: public testing::Test {
protected:
  void TearDown() override {
    set_live(OURS, false);
    set_live(output_name(2), false);
  }

  // What monitor_to_capture() chooses while the host has these other monitors.
  static std::string choice(const std::string &name, std::vector<std::string> others) {
    return monitor_to_capture(name, [&others]() {
      add_live(others);
      return others;
    });
  }

  const std::string OURS = output_name(1);
};

TEST_F(VirtualMonitorCaptureTest, WithoutVirtualMonitorNothingChanges) {
  EXPECT_EQ(choice("", {}), "");
  EXPECT_EQ(choice("DP-1", {"DP-1"}), "");
  EXPECT_EQ(choice(OURS, {"DP-1"}), "");
}

TEST_F(VirtualMonitorCaptureTest, OnlyTheVirtualMonitorIsCapturedThroughKwin) {
  set_live(OURS, true);
  EXPECT_EQ(choice(OURS, {"DP-1"}), OURS);
  EXPECT_EQ(choice("DP-1", {"DP-1"}), "");
  EXPECT_EQ(choice("", {"DP-1"}), "");
}

TEST_F(VirtualMonitorCaptureTest, EachSessionGetsItsOwnVirtualMonitor) {
  set_live(OURS, true);
  set_live(output_name(2), true);
  EXPECT_EQ(choice(output_name(2), {}), output_name(2));
}

// The encoder probe of a host without a lit monitor
TEST_F(VirtualMonitorCaptureTest, VirtualMonitorStandsInWhenThereIsNoOther) {
  set_live(OURS, true);
  EXPECT_EQ(choice("", {}), OURS);
  EXPECT_EQ(choice("DP-1", {}), OURS);
}

TEST_F(VirtualMonitorCaptureTest, RemovedVirtualMonitorIsForgotten) {
  set_live(OURS, true);
  set_live(OURS, false);
  EXPECT_EQ(choice(OURS, {}), "");
}

TEST_F(VirtualMonitorCaptureTest, VirtualMonitorIsListedOnceAndLast) {
  set_live(OURS, true);
  std::vector<std::string> names {"DP-1"};
  add_live(names);
  add_live(names);
  EXPECT_EQ(names, (std::vector<std::string> {"DP-1", OURS}));
}

TEST_F(VirtualMonitorCaptureTest, CaptureListsTheVirtualMonitorWhateverItsMethod) {
  EXPECT_FALSE(std::ranges::contains(platf::display_names(platf::mem_type_e::system), OURS));
  set_live(OURS, true);
  EXPECT_TRUE(std::ranges::contains(platf::display_names(platf::mem_type_e::system), OURS));
}

TEST(VirtualDisplayKwinTests, ParsesOutputsAndModes) {
  const auto outputs = parse_outputs(MONITORS);
  ASSERT_EQ(outputs.size(), 3u);
  EXPECT_EQ(outputs[0].name, "DP-1");
  EXPECT_TRUE(outputs[0].connected);
  EXPECT_FALSE(outputs[1].connected);
  ASSERT_EQ(outputs[2].modes.size(), 3u);
  EXPECT_EQ(outputs[2].modes[1].id, "5");
  EXPECT_EQ(outputs[2].modes[1].refresh_mhz, 119982);
}

TEST(VirtualDisplayKwinTests, UnexpectedJsonGivesNoOutputs) {
  EXPECT_TRUE(parse_outputs("").empty());
  EXPECT_TRUE(parse_outputs(R"({"outputs": [{"name": 3}]})").empty());
}

TEST(VirtualDisplayKwinTests, SameRefreshAllowsRoundingOnly) {
  EXPECT_TRUE(same_refresh(119930, make_request(1920, 1080, 120000)));
  EXPECT_FALSE(same_refresh(119500, make_request(1920, 1080, 120000)));
  EXPECT_FALSE(same_refresh(119930, make_request(3840, 2160, 120000)));
}

TEST(VirtualDisplayKwinTests, ClosestModePrefersTheNearestRefreshOfTheSize) {
  const auto mode = closest_mode(parse_outputs(MONITORS), output_name(1), make_request(1920, 1080, 144000));
  ASSERT_TRUE(mode);
  EXPECT_EQ(mode->id, "5");
}

TEST(VirtualDisplayKwinTests, ClosestModeNeedsTheSize) {
  EXPECT_FALSE(closest_mode(parse_outputs(MONITORS), output_name(1), make_request(2560, 1440, 60000)));
}

TEST(VirtualDisplayKwinTests, ClosestModeNeedsTheOutput) {
  EXPECT_FALSE(closest_mode(parse_outputs(MONITORS), output_name(2), make_request(1920, 1080, 60000)));
}

TEST(VirtualDisplayKwinTests, CustomModeArgumentUsesMillihertz) {
  EXPECT_EQ(custom_mode_argument("Virtual-a", make_request(2560, 1440, 119880)), "output.Virtual-a.addCustomMode.2560.1440.119880.full");
}

TEST(VirtualDisplayKwinTests, EnableArgumentsSkipUnpluggedAndUnknownOutputs) {
  const std::vector<std::string> names {"DP-1", "HDMI-A-1", "DP-9"};
  EXPECT_EQ(enable_arguments(parse_outputs(MONITORS), names, false), std::vector<std::string> {"output.DP-1.disable"});
  EXPECT_EQ(enable_arguments(parse_outputs(MONITORS), names, true), std::vector<std::string> {"output.DP-1.enable"});
}

// Changes the monitors of the session it runs in, so it only runs on request: REMOTE_ULTRA_TEST_KWIN=1
// inside `kwin_wayland --virtual`, whose own outputs play the physical monitors.
class VirtualDisplayKwinSessionTest: public testing::Test {
protected:
  void SetUp() override {
    if (!std::getenv("REMOTE_ULTRA_TEST_KWIN")) {
      GTEST_SKIP() << "REMOTE_ULTRA_TEST_KWIN is not set";
    }
    backend = make_backend();
    ASSERT_TRUE(backend);
    ASSERT_TRUE(backend->has_physical_display());
  }

  void TearDown() override {
    config::virtual_display.lock_on_disconnect = false;
  }

  static std::string output_of(const char *command) {
    std::string text;
    if (auto *pipe = popen(command, "r")) {
      char buffer[4096];
      while (const auto size = fread(buffer, 1, sizeof(buffer), pipe)) {
        text.append(buffer, size);
      }
      pclose(pipe);
    }
    return text;
  }

  static bool is_locked() {
    return output_of("dbus-send --session --print-reply --dest=org.freedesktop.ScreenSaver /org/freedesktop/ScreenSaver org.freedesktop.ScreenSaver.GetActive").contains("boolean true");
  }

  // KWin handles the end of a process on its own time.
  bool wait_for_physical_display() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds {30};
    while (std::chrono::steady_clock::now() < deadline) {
      if (backend->has_physical_display()) {
        return true;
      }
    }
    return false;
  }

  static void crash_while_dark() {
    EXPECT_EXIT(
      {
        const auto crashing = make_backend();
        const auto monitor = crashing->create(make_request(1920, 1080, 60000));
        std::_Exit(monitor && crashing->set_physical_dark(true) ? 0 : 1);
      },
      testing::ExitedWithCode(0),
      ""
    );
  }

  // Asks kscreen-doctor, not the backend: "WIDTHxHEIGHT@MILLIHERTZ" or "absent".
  static std::string current_mode(const std::string &name) {
    const auto config = nlohmann::json::parse(output_of("kscreen-doctor --json"));  // named: GCC 14 destroys a temporary before the loop runs
    for (const auto &output : config.at("outputs")) {
      if (output.at("name") != name) {
        continue;
      }
      for (const auto &mode : output.at("modes")) {
        if (mode.at("id") == output.at("currentModeId")) {
          return std::format("{}x{}@{:.0f}", mode.at("size").at("width").get<int>(), mode.at("size").at("height").get<int>(), mode.at("refreshRate").get<double>() * 1000);
        }
      }
    }
    return "absent";
  }

  std::unique_ptr<backend_t> backend;
};

TEST_F(VirtualDisplayKwinSessionTest, CreatesTheRequestedModeAndRemovesIt) {
  auto monitor = backend->create(make_request(1920, 1080, 120000));
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ((*monitor)->selector(), output_name(1));
  EXPECT_EQ(current_mode(output_name(1)), "1920x1080@119930");

  monitor->reset();
  EXPECT_EQ(current_mode(output_name(1)), "absent");
}

TEST_F(VirtualDisplayKwinSessionTest, SameMonitorTakesANewMode) {
  ASSERT_TRUE(backend->create(make_request(1920, 1080, 120000)));
  const auto monitor = backend->create(make_request(2560, 1440, 60000));
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ(current_mode(output_name(1)), "2560x1440@60000");
}

TEST_F(VirtualDisplayKwinSessionTest, ForcedCaptureOfAnotherKindHasAReason) {
  const auto capture = std::exchange(config::video.capture, "kms");
  EXPECT_FALSE(make_backend());
  EXPECT_TRUE(capture_blocker().contains("set to kms"));
  config::video.capture = capture;
  EXPECT_EQ(capture_blocker(), "");
}

TEST_F(VirtualDisplayKwinSessionTest, DarkEndsWithRelight) {
  auto monitor = backend->create(make_request(1920, 1080, 60000));
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_TRUE(backend->set_physical_dark(true));
  EXPECT_FALSE(backend->has_physical_display());

  monitor->reset();
  EXPECT_TRUE(backend->set_physical_dark(false));
  EXPECT_TRUE(backend->has_physical_display());
}

TEST_F(VirtualDisplayKwinSessionTest, RemovingOneOfTwoMonitorsStaysDark) {
  auto first = backend->create(make_request(1920, 1080, 60000));
  ASSERT_TRUE(first) << first.error();
  ASSERT_TRUE(backend->set_physical_dark(true));
  const auto second = backend->create(make_request(1280, 720, 60000, 2));
  ASSERT_TRUE(second) << second.error();
  EXPECT_FALSE(backend->has_physical_display());

  first->reset();
  EXPECT_FALSE(backend->has_physical_display());
  EXPECT_TRUE(backend->set_physical_dark(false));
}

TEST_F(VirtualDisplayKwinSessionTest, NextSessionWithoutPrivacyKeepsPhysicalDisplaysOn) {
  {
    const auto monitor = backend->create(make_request(1920, 1080, 60000, 3));
    ASSERT_TRUE(monitor) << monitor.error();
    ASSERT_TRUE(backend->set_physical_dark(true));
  }
  ASSERT_TRUE(backend->set_physical_dark(false));

  const auto monitor = backend->create(make_request(1920, 1080, 60000, 3));
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_TRUE(backend->has_physical_display());
}

TEST_F(VirtualDisplayKwinSessionTest, RecoverRelightsAfterACrash) {
  const auto unexpected = []() {
    ADD_FAILURE() << "nothing to recover";
  };
  EXPECT_FALSE(backend->recover(unexpected));
  crash_while_dark();
  bool called = false;
  EXPECT_TRUE(backend->recover([&called]() {
    called = true;
  }));
  EXPECT_TRUE(called);
  EXPECT_TRUE(backend->has_physical_display());
  EXPECT_FALSE(backend->recover(unexpected));
}

// Last: nothing in this session can unlock it again.
TEST_F(VirtualDisplayKwinSessionTest, CrashLocksBeforePhysicalDisplaysTurnOn) {
  ASSERT_FALSE(is_locked());
  config::virtual_display.lock_on_disconnect = true;
  crash_while_dark();
  // KWin turns them on by itself when the last virtual monitor goes, without waiting for recover().
  ASSERT_TRUE(wait_for_physical_display());
  EXPECT_TRUE(is_locked());
}

#endif
