/**
 * @file tests/unit/remote_ultra/test_desktop_layout.cpp
 * @brief Test src/remote_ultra/linux/desktop_layout.*.
 */
#ifdef __linux__

  // test includes
  #include "../../tests_common.h"

  // standard includes
  #include <chrono>
  #include <cstdlib>
  #include <format>
  #include <memory>
  #include <thread>
  #include <utility>
  #include <vector>

  // local includes
  #include <src/config.h>
  #include <src/globals.h>
  #include <src/input.h>
  #include <src/platform/virtualhid_input.h>
  #include <src/remote_ultra/linux/desktop_layout.h>
  #include <src/video.h>
  #ifdef SUNSHINE_BUILD_KWIN
    #include <src/platform/linux/pipewire.cpp>
    #include <src/remote_ultra/linux/virtual_display_kwin.h>
  #endif
  #if defined(SUNSHINE_BUILD_DRM) && defined(SUNSHINE_BUILD_WAYLAND)
    #include <drm_mode.h>
    #include <src/platform/linux/kms_display.h>
    #include <src/platform/linux/wayland.h>

namespace platf {
  void correlate_to_wayland(std::vector<kms::card_descriptor_t> &cds, const std::vector<std::unique_ptr<wl::monitor_t>> &monitors);
}
  #endif

using namespace remote_ultra::desktop_layout;

namespace {
  /**
   * @brief Touch port of the right one of two 1920x1080 monitors, streamed at its own size.
   */
  input::touch_port_t right_monitor() {
    return {
      {
        .offset_x = 1920,
        .offset_y = 0,
        .width = 1920,
        .height = 1080,
        .logical_width = 1920,
        .logical_height = 1080,
        .output_name = "DP-2",
      },
      3840,
      1080,
      0.0F,
      0.0F,
      1.0F,
      1.0F,
      3840,
      1080,
    };
  }

  platf::touch_port_t area(int x, int y, int width, int height, int logical_width, int logical_height) {
    return {.offset_x = x, .offset_y = y, .width = width, .height = height, .logical_width = logical_width, .logical_height = logical_height};
  }
}  // namespace

TEST(DesktopLayoutTests, FollowsAMonitorAddedOnTheRight) {
  auto port = right_monitor();
  apply(port, {area(0, 0, 5760, 1080, 5760, 1080), {{"DP-2", area(1920, 0, 1920, 1080, 1920, 1080)}}});
  EXPECT_EQ(port.env_logical_width, 5760);
  EXPECT_EQ(port.env_width, 5760);
  EXPECT_EQ(port.offset_x, 1920);
}

TEST(DesktopLayoutTests, FollowsTheStreamedMonitorToItsNewPlace) {
  auto port = right_monitor();
  apply(port, {area(-1280, -200, 3840, 1280, 3840, 1280), {{"DP-2", area(640, -200, 1920, 1080, 1920, 1080)}}});
  EXPECT_EQ(port.env_offset_x, -1280);
  EXPECT_EQ(port.env_offset_y, -200);
  EXPECT_EQ(port.env_logical_height, 1280);
  EXPECT_EQ(port.offset_x, 640);
  EXPECT_EQ(port.offset_y, -200);
}

TEST(DesktopLayoutTests, FollowsTheScaleOfTheStreamedMonitorThereAndBack) {
  auto port = right_monitor();
  const layout_t scaled {area(0, 0, 3840, 1080, 2880, 1080), {{"DP-2", area(1920, 0, 1920, 1080, 960, 540)}}};
  apply(port, scaled);
  apply(port, scaled);
  EXPECT_EQ(port.logical_width, 960);
  EXPECT_EQ(port.logical_height, 540);
  EXPECT_FLOAT_EQ(port.scalar_tpcoords, 2.0F);

  apply(port, {area(0, 0, 3840, 1080, 3840, 1080), {{"DP-2", area(1920, 0, 1920, 1080, 1920, 1080)}}});
  EXPECT_FLOAT_EQ(port.scalar_tpcoords, 1.0F);
}

TEST(DesktopLayoutTests, KeepsThePlaceOfAMonitorItDoesNotKnow) {
  auto port = right_monitor();
  apply(port, {area(0, 0, 5760, 1080, 5760, 1080), {{"DP-1", area(0, 0, 1920, 1080, 1920, 1080)}}});
  EXPECT_EQ(port.env_logical_width, 5760);
  EXPECT_EQ(port.offset_x, 1920);
}

TEST(DesktopLayoutTests, KeepsThePortWhileTheLayoutIsUnknown) {
  auto port = right_monitor();
  apply(port, {});
  EXPECT_EQ(port.env_logical_width, 3840);
  EXPECT_EQ(port.logical_width, 1920);
}

TEST(DesktopLayoutTests, KeepsThePortOfACaptureWithoutTheLogicalDesktop) {
  auto port = right_monitor();
  port.env_logical_width = 0;
  port.env_logical_height = 0;
  apply(port, {area(0, 0, 5760, 1080, 5760, 1080), {{"DP-2", area(0, 0, 1920, 1080, 1920, 1080)}}});
  EXPECT_EQ(port.env_width, 3840);
  EXPECT_EQ(port.offset_x, 1920);
}

  #ifdef SUNSHINE_BUILD_WAYLAND
TEST(DesktopLayoutTests, ACaptureWithoutTheLayoutStartsAgainOnceForEachThatComes) {
  const auto monitor = area(0, 0, 1920, 1080, 0, 0);
  const auto start = revision();
  publish({});
  EXPECT_FALSE(outdated(monitor, start));

  publish({area(0, 0, 1920, 1080, 1920, 1080), {{"DP-1", area(0, 0, 1920, 1080, 1920, 1080)}}});
  EXPECT_TRUE(outdated(monitor, start));
  const auto restarted = revision();
  EXPECT_FALSE(outdated(monitor, restarted));

  publish({});
  EXPECT_FALSE(outdated(monitor, restarted));
}

TEST(DesktopLayoutTests, ACaptureWithTheLayoutStartsAgainOnlyWhenItsMonitorIsTurned) {
  auto monitor = area(0, 0, 1920, 1080, 1920, 1080);
  monitor.output_name = "DP-1";
  const auto start = revision();
  auto moved = monitor;
  moved.offset_x = 1280;
  publish({area(0, 0, 3200, 1080, 3200, 1080), {{"DP-1", moved}}});
  EXPECT_FALSE(outdated(monitor, start));

  auto turned = monitor;
  turned.transform = 1;
  publish({area(0, 0, 1080, 1920, 1080, 1920), {{"DP-1", turned}}});
  EXPECT_TRUE(outdated(monitor, start));
  publish({});
}
  #endif

  #if defined(SUNSHINE_BUILD_DRM) && defined(SUNSHINE_BUILD_WAYLAND)
TEST(DesktopLayoutTests, KmsLearnsFromTheCompositorHowItsMonitorIsTurned) {
  std::vector<platf::kms::card_descriptor_t> cards(1);
  cards[0].crtc_to_monitor[51] = {.type = DRM_MODE_CONNECTOR_DisplayPort, .index = 1, .viewport = {.width = 1920, .height = 1080}};
  std::vector<std::unique_ptr<wl::monitor_t>> monitors;
  monitors.push_back(std::make_unique<wl::monitor_t>(nullptr));
  monitors[0]->name = "DP-1";
  monitors[0]->viewport = area(0, 0, 1920, 1080, 1080, 1920);
  monitors[0]->viewport.transform = WL_OUTPUT_TRANSFORM_90;

  platf::correlate_to_wayland(cards, monitors);
  EXPECT_EQ(cards[0].crtc_to_monitor[51].viewport.logical_width, 1080);
  EXPECT_EQ(cards[0].crtc_to_monitor[51].viewport.transform, WL_OUTPUT_TRANSFORM_90);
}
  #endif

  #ifdef SUNSHINE_BUILD_KWIN
namespace {
  class pipewire_picture_t: public pipewire::pipewire_display_t {
  public:
    int configure_stream(const std::string &, int &, uint32_t &, uint64_t &) override {
      return -1;
    }
  };
}  // namespace

// Changes the monitors of the session it runs in: see VirtualDisplayKwinSessionTest.
class DesktopLayoutKwinSessionTest: public ::testing::Test {
protected:
  void SetUp() override {
    if (!std::getenv("REMOTE_ULTRA_TEST_KWIN")) {
      GTEST_SKIP() << "REMOTE_ULTRA_TEST_KWIN is not set";
    }
    // Its thread never ends, so one serves all of these tests
    static const bool started = [] {
      start();
      return true;
    }();
    ASSERT_TRUE(started);
    backend = remote_ultra::virtual_display::make_backend();
    ASSERT_TRUE(backend);

    config::input.mouse = true;
    auto platform_input = platf::input();
    context = &platf::virtualhid::get_input_context(platform_input);
    *context = platf::virtualhid::input_context_t {lvh::BackendKind::fake};
    input::testing::set_platform_input(std::move(platform_input));
    stream = input::alloc(mail, "client");
  }

  void TearDown() override {
    if (stream) {
      input::reset(stream);
      while (auto task = task_pool.pop()) {
        (*task)->run();
      }
      input::testing::set_platform_input({});
    }
  }

  template<class T>
  static bool wait_until(const T &reached) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds {30};
    while (!reached() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::yield();
    }
    return reached();
  }

  static bool follow_until(input::touch_port_t &port, const auto &reached) {
    return wait_until([&]() {
      follow(port);
      return reached();
    });
  }

  std::unique_ptr<remote_ultra::virtual_display::backend_t> backend;
  platf::virtualhid::input_context_t *context = nullptr;
  safe::mail_t mail = std::make_shared<safe::mail_raw_t>();
  std::shared_ptr<input::input_t> stream;
};

TEST_F(DesktopLayoutKwinSessionTest, SeesAMonitorComeAndGo) {
  auto port = right_monitor();
  ASSERT_TRUE(follow_until(port, [&port]() {
    return port.env_logical_width == 1280;
  }));

  auto monitor = backend->create({.width = 1600, .height = 900, .refresh_mhz = 60000});
  ASSERT_TRUE(monitor) << monitor.error();
  port.output_name = (*monitor)->selector();
  EXPECT_TRUE(follow_until(port, [&port]() {
    return port.env_logical_width == 1280 + 1600 && port.logical_width == 1600;
  }));

  // A stream whose capture still has the old desktop
  mail->event<input::touch_port_t>(mail::touch_port)->raise(right_monitor());
  input::testing::send_absolute_mouse_packet(stream, 100, 50, 1920, 1080);
  EXPECT_EQ(context->mouse_desktop.width, 1280 + 1600);

  monitor->reset();
  EXPECT_TRUE(follow_until(port, [&port]() {
    return port.env_logical_width == 1280;
  }));
}

TEST_F(DesktopLayoutKwinSessionTest, FollowsARotatedAndScaledMonitor) {
  auto monitor = backend->create({.id = 1, .width = 1600, .height = 900, .refresh_mhz = 60000});
  ASSERT_TRUE(monitor) << monitor.error();
  const auto name = (*monitor)->selector();
  ASSERT_EQ(std::system(std::format("kscreen-doctor output.{0}.rotation.left output.{0}.scale.1.25", name).c_str()), 0);
  auto port = right_monitor();
  port.output_name = name;
  ASSERT_TRUE(follow_until(port, [&port]() {
    return port.logical_width == 720 && port.logical_height == 1280;
  }));

  // What KWin sends for a real monitor turned like this; it never turns the picture of a virtual one
  ASSERT_TRUE(pipewire::pipewire_display_t::init_pipewire_and_check_hwdevice_type(platf::mem_type_e::system));
  const auto display = std::make_shared<pipewire_picture_t>();
  display->output_name = name;
  display->offset_x = port.offset_x;
  display->offset_y = port.offset_y;
  display->width = 900;
  display->height = 1600;
  display->verify_and_update_display_parameters();
  const video::config_t config {900, 1600, 60, 6000, 4000, 1, 1, 1, 0, 0, 0, 0, name};

  const auto expect_pointer = [&](const int desktop_width) {
    mail->event<input::touch_port_t>(mail::touch_port)->raise(video::make_port(display.get(), config));
    input::testing::send_absolute_mouse_packet(stream, 450, 400, 900, 1600);
    EXPECT_EQ(context->mouse_desktop.width, desktop_width);
    const auto event = context->mouse->last_submitted_event();
    EXPECT_NEAR(event.absolute_x, port.offset_x + 360, 2);
    EXPECT_NEAR(event.absolute_y, port.offset_y + 320, 2);
  };
  expect_pointer(1280 + 720);

  auto second = backend->create({.id = 2, .width = 1024, .height = 768, .refresh_mhz = 60000});
  ASSERT_TRUE(second) << second.error();
  ASSERT_TRUE(follow_until(port, [&port]() {
    return port.env_logical_width == 1280 + 720 + 1024;
  }));
  expect_pointer(1280 + 720 + 1024);
}

// Last: every program connected to KWin loses it. The script that runs these tests starts KWin again.
TEST_F(DesktopLayoutKwinSessionTest, FollowsACompositorThatRestarts) {
  auto port = right_monitor();
  ASSERT_TRUE(follow_until(port, [&port]() {
    return port.env_logical_width == 1280;
  }));

  const auto before = revision();
  ASSERT_EQ(std::system("pkill -x kwin_wayland"), 0);
  EXPECT_TRUE(wait_until([]() {
    auto stale = right_monitor();
    follow(stale);
    return stale.env_logical_width == right_monitor().env_logical_width;
  }));

  port = right_monitor();
  EXPECT_TRUE(follow_until(port, [&port]() {
    return port.env_logical_width == 1280;
  }));
  EXPECT_NE(revision(), before);
}
  #endif

#endif
