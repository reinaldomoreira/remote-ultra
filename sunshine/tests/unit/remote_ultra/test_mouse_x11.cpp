/**
 * @file tests/unit/remote_ultra/test_mouse_x11.cpp
 * @brief Test the absolute mouse on an X11 server without access to uinput.
 */
// test includes
#include "../../tests_common.h"

#if defined __linux__ && defined SUNSHINE_BUILD_X11
  // standard includes
  #include <chrono>
  #include <cstdlib>
  #include <memory>

  // local includes
  #include <src/config.h>
  #include <src/platform/virtualhid_input.h>

  // lib includes, last because Xlib defines macros such as `None` and `Bool`
  #include <X11/Xlib.h>

// Moves the pointer of the X server it runs on, so it only runs on request: REMOTE_ULTRA_TEST_X11=1 inside xvfb-run.
TEST(MouseX11Test, ReachesAQuarterOfTheScreenWithoutUinput) {
  if (!std::getenv("REMOTE_ULTRA_TEST_X11")) {
    GTEST_SKIP() << "REMOTE_ULTRA_TEST_X11 is not set";
  }
  config::input.mouse = true;
  platf::virtualhid::input_context_t context;
  ASSERT_TRUE(context.runtime);
  if (context.runtime->capabilities().supports_touchscreen) {
    GTEST_SKIP() << "uinput is accessible";
  }
  const std::unique_ptr<Display, decltype(&XCloseDisplay)> display {XOpenDisplay(nullptr), XCloseDisplay};
  ASSERT_TRUE(display);
  const int width = DisplayWidth(display.get(), DefaultScreen(display.get()));
  const int height = DisplayHeight(display.get(), DefaultScreen(display.get()));

  context.start_stream();
  ASSERT_TRUE(context.mouse);
  const platf::touch_port_t screen {.offset_x = 0, .offset_y = 0, .width = width, .height = height, .logical_width = width, .logical_height = height};
  platf::virtualhid::abs_mouse(context, screen, static_cast<float>(width) / 4, static_cast<float>(height) / 4);

  Window root;
  Window child;
  int x = 0;
  int y = 0;
  int window_x;
  int window_y;
  unsigned int buttons;
  // Not the middle, where the server puts the pointer at the start. The move comes from another connection.
  const auto arrived = [&]() {
    return std::abs(x - width / 4) <= 1 && std::abs(y - height / 4) <= 1;
  };
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds {10};
  while (!arrived() && std::chrono::steady_clock::now() < deadline) {
    ASSERT_TRUE(XQueryPointer(display.get(), DefaultRootWindow(display.get()), &root, &child, &x, &y, &window_x, &window_y, &buttons));
  }
  EXPECT_TRUE(arrived()) << x << ',' << y << " on " << width << 'x' << height;
  context.stop_stream();
}
#endif
