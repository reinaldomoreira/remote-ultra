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
  #include <memory>
  #include <thread>
  #include <utility>

  // local includes
  #include <src/config.h>
  #include <src/globals.h>
  #include <src/input.h>
  #include <src/platform/virtualhid_input.h>
  #include <src/remote_ultra/linux/desktop_layout.h>
  #ifdef SUNSHINE_BUILD_KWIN
    #include <src/remote_ultra/linux/virtual_display_kwin.h>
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

  #ifdef SUNSHINE_BUILD_KWIN
// Changes the monitors of the session it runs in: see VirtualDisplayKwinSessionTest.
TEST(DesktopLayoutKwinSessionTest, SeesAMonitorComeAndGo) {
  if (!std::getenv("REMOTE_ULTRA_TEST_KWIN")) {
    GTEST_SKIP() << "REMOTE_ULTRA_TEST_KWIN is not set";
  }
  auto port = right_monitor();
  const auto follow_until = [&port](const auto &reached) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds {30};
    while (!reached() && std::chrono::steady_clock::now() < deadline) {
      follow(port);
      std::this_thread::yield();
    }
    return reached();
  };
  start();
  ASSERT_TRUE(follow_until([&port]() {
    return port.env_logical_width == 1280;
  }));

  const auto backend = remote_ultra::virtual_display::kwin::make_backend();
  ASSERT_TRUE(backend);
  auto monitor = backend->create({.width = 1600, .height = 900, .refresh_mhz = 60000});
  ASSERT_TRUE(monitor) << monitor.error();
  port.output_name = (*monitor)->selector();
  EXPECT_TRUE(follow_until([&port]() {
    return port.env_logical_width == 1280 + 1600 && port.logical_width == 1600;
  }));

  // A stream whose capture still has the old desktop
  config::input.mouse = true;
  auto platform_input = platf::input();
  auto &context = platf::virtualhid::get_input_context(platform_input);
  context = platf::virtualhid::input_context_t {lvh::BackendKind::fake};
  input::testing::set_platform_input(std::move(platform_input));
  auto mail = std::make_shared<safe::mail_raw_t>();
  auto stream = input::alloc(mail, "client");
  mail->event<input::touch_port_t>(mail::touch_port)->raise(right_monitor());
  input::testing::send_absolute_mouse_packet(stream, 100, 50, 1920, 1080);
  EXPECT_EQ(context.mouse_desktop.width, 1280 + 1600);
  input::reset(stream);
  while (auto task = task_pool.pop()) {
    (*task)->run();
  }
  input::testing::set_platform_input({});

  monitor->reset();
  EXPECT_TRUE(follow_until([&port]() {
    return port.env_logical_width == 1280;
  }));
}
  #endif

#endif
