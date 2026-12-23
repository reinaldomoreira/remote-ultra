/**
 * @file tests/unit/remote_ultra/test_virtual_display_kwin.cpp
 * @brief Test src/remote_ultra/linux/virtual_display_kwin.*.
 */
#ifdef SUNSHINE_BUILD_KWIN

  // test includes
  #include "../../tests_common.h"

  // standard includes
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
  #include <src/platform/linux/misc.h>
  #include <src/remote_ultra/linux/virtual_display_kwin.h>
  #include <src/video.h>
  #include <src/video_capture_groups.h>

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

TEST(VirtualDisplayKwinTests, StreamOfAPhysicalMonitorWaitsForItInsteadOfAVirtualOne) {
  platf::reset_capture_sources_for_testing();
  const video::display_source_t source {
    .map_output_name = [](const std::string &name) {
      return name;
    },
    .display_names = [](platf::mem_type_e) {
      return std::vector {output_name(1)};
    },
  };
  std::vector<std::string> names {"DP-1"};
  int index = 0;
  video::refresh_displays(platf::mem_type_e::system, names, index, {}, source);
  EXPECT_EQ(names.at(index), "DP-1");
}

TEST(VirtualDisplayKwinTests, StreamWithoutAMonitorYetTakesTheVirtualOne) {
  platf::reset_capture_sources_for_testing();
  const video::display_source_t source {
    .map_output_name = [](const std::string &name) {
      return name;
    },
    .display_names = [](platf::mem_type_e) {
      return std::vector {output_name(1)};
    },
  };
  std::vector<std::string> names;
  int index = -1;
  video::refresh_displays(platf::mem_type_e::system, names, index, {}, source);
  EXPECT_EQ(names.at(index), output_name(1));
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

// Automatic capture that found nothing yet, as KMS without a lit screen: the outputs of this session are KWin's alone.
class VirtualDisplayKwinCaptureSessionTest: public VirtualDisplayKwinSessionTest {
protected:
  void SetUp() override {
    platf::reset_capture_sources_for_testing();
    platf::set_kms_verifier_for_testing([]() {
      return false;
    });
    VirtualDisplayKwinSessionTest::SetUp();
  }

  void TearDown() override {
    platf::set_kms_verifier_for_testing({});
    VirtualDisplayKwinSessionTest::TearDown();
  }

  static std::string captured(const std::string &name) {
    const auto display = platf::display(platf::mem_type_e::system, name, {.width = 1280, .height = 720, .framerate = 60});
    return display ? display->output_name : "nothing";
  }

  const std::string ours = output_name(1);
};

TEST_F(VirtualDisplayKwinCaptureSessionTest, VirtualMonitorIsCapturedThroughKwinWhateverTheMethod) {
  const auto monitor = backend->create(make_request(1280, 720, 60000));
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ(captured(ours), ours);
}

TEST_F(VirtualDisplayKwinCaptureSessionTest, MissingVirtualMonitorIsNotReplacedByAnother) {
  EXPECT_EQ(captured(ours), "nothing");
}

TEST_F(VirtualDisplayKwinCaptureSessionTest, VirtualMonitorIsListedOnlyWithoutPhysicalOnes) {
  const auto monitor = backend->create(make_request(1280, 720, 60000));
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ(platf::display_names(platf::mem_type_e::unknown), std::vector<std::string> {});
  ASSERT_TRUE(backend->set_physical_dark(true));
  EXPECT_EQ(platf::display_names(platf::mem_type_e::unknown), std::vector<std::string> {ours});
  EXPECT_TRUE(backend->set_physical_dark(false));
}

TEST_F(VirtualDisplayKwinCaptureSessionTest, EncodersAreProbedWithTheVirtualMonitorWhenCaptureHasNoOther) {
  EXPECT_EQ(probe_output("DP-1"), "DP-1");
  const auto monitor = backend->create(make_request(1280, 720, 60000));
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ(probe_output("DP-1"), ours);
}

TEST_F(VirtualDisplayKwinCaptureSessionTest, VirtualMonitorThatKwinTurnedOffDoesNotExist) {
  const auto name = output_name(4);  // KWin may remember that it is off
  const auto monitor = backend->create(make_request(1280, 720, 60000, 4));
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ(existing(), std::vector<std::string> {name});
  output_of(std::format("kscreen-doctor output.{}.disable", name).c_str());
  EXPECT_EQ(existing(), std::vector<std::string> {});
  EXPECT_EQ(captured(name), "nothing");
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
