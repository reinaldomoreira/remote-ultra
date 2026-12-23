// TEMPORARY proof on the CI runner; dropped before the PR
#ifdef _WIN32
#include "../../tests_common.h"

#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

// clang-format off
#include <winsock2.h>
#include <Windows.h>
// clang-format on

extern "C" {
#include <moonlight-common-c/src/Limelight.h>
}

#include "src/globals.h"
#include "src/input.h"
#include "src/platform/virtualhid_input.h"

namespace {
  struct seen_t {
    WPARAM message;
    POINT at;
  };

  std::mutex seen_mutex;
  std::vector<seen_t> seen;

  LRESULT CALLBACK hook(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION) {
      const std::scoped_lock lock {seen_mutex};
      seen.push_back({message, reinterpret_cast<MSLLHOOKSTRUCT *>(data)->pt});
    }
    return CallNextHookEx(nullptr, code, message, data);
  }

  std::vector<seen_t> take() {
    using namespace std::chrono_literals;
    std::this_thread::sleep_for(50ms);
    const std::scoped_lock lock {seen_mutex};
    return std::exchange(seen, {});
  }
}  // namespace

// The two halves of the runner's screen play two monitors: the mouse is replaced as for real ones.
TEST(TemporaryWindowsMouse, ChangesMonitor) {
  if (!std::getenv("WINDOWS_MOUSE")) {
    GTEST_SKIP();
  }
  std::promise<DWORD> ready;
  std::thread listener {[&ready]() {
    const auto installed = SetWindowsHookExW(WH_MOUSE_LL, hook, GetModuleHandleW(nullptr), 0);
    EXPECT_NE(installed, nullptr);
    ready.set_value(GetCurrentThreadId());
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    }
    UnhookWindowsHookEx(installed);
  }};
  const auto listener_id = ready.get_future().get();
  auto platform_input = platf::input();
  auto &context = platf::virtualhid::get_input_context(platform_input);
  input::testing::set_platform_input(std::move(platform_input));

  const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
  const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  const int half = width / 2;
  std::cout << "screen " << width << 'x' << height << std::endl;
  const auto open = [&](const char *name, int offset) {
    auto mail = std::make_shared<safe::mail_raw_t>();
    auto stream = input::alloc(mail, "proof", name);
    mail->event<input::touch_port_t>(mail::touch_port)->raise(input::touch_port_t {{.offset_x = offset, .offset_y = 0, .width = half, .height = height, .logical_width = half, .logical_height = height}, width, height, 0.0F, 0.0F, 1.0F, 1.0F, width, height});
    return std::pair {mail, stream};
  };
  auto [left_mail, left] = open("left", 0);
  auto [right_mail, right] = open("right", half);
  const auto move = [&](auto &stream, int x, int y) {
    input::testing::send_absolute_mouse_packet(stream, static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), static_cast<std::int16_t>(half), static_cast<std::int16_t>(height));
  };
  const auto close_to = [](const POINT &at, int x, int y) {
    return std::abs(at.x - x) <= 1 && std::abs(at.y - y) <= 1;
  };

  constexpr int trials = 40;
  int replaced = 0;
  int clicks = 0;
  int drags = 0;
  for (int trial = 0; trial < trials; ++trial) {
    const int x = 50 + trial * 5;
    move(left, x, 200);
    const auto before = context.mouse->device_id();
    take();
    // No pause between the first position on the other monitor and the click
    move(right, x, 300);
    input::testing::send_mouse_button_packet(right, BUTTON_MIDDLE, false);
    input::testing::send_mouse_button_packet(right, BUTTON_MIDDLE, true);
    replaced += context.mouse->device_id() != before;
    auto events = take();
    clicks += events.size() == 3 && events[1].message == WM_MBUTTONDOWN && close_to(events[1].at, half + x, 300) && events[2].message == WM_MBUTTONUP;

    move(left, x, 200);
    input::testing::send_mouse_button_packet(left, BUTTON_MIDDLE, false);
    take();
    move(right, x, 400);
    move(right, x, 420);
    events = take();
    bool held = (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
    for (const auto &event : events) {
      held &= event.message == WM_MOUSEMOVE;
    }
    held &= !events.empty() && close_to(events.back().at, half + x, 420);
    input::testing::send_mouse_button_packet(left, BUTTON_MIDDLE, true);
    events = take();
    drags += held && events.size() == 1 && events[0].message == WM_MBUTTONUP && (GetAsyncKeyState(VK_MBUTTON) & 0x8000) == 0;
  }
  std::cout << "of " << trials << ": mouse replaced " << replaced << ", clicks right " << clicks << ", drags right " << drags << std::endl;
  EXPECT_EQ(clicks, trials);
  EXPECT_EQ(drags, trials);
  EXPECT_EQ(replaced, trials);

  input::reset(right);
  input::reset(left);
  input::testing::set_platform_input({});
  PostThreadMessageW(listener_id, WM_QUIT, 0, 0);
  listener.join();
}
#endif
