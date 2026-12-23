// TEMPORARY proof, run by tooling/temporary-two-monitors.mjs; dropped before the PR
#include "../../tests_common.h"

#include <chrono>
#include <cstdlib>
#include <memory>
#include <thread>

extern "C" {
#include <moonlight-common-c/src/Limelight.h>
}

#include "src/globals.h"
#include "src/input.h"

TEST(TemporaryTwoMonitors, Stream) {
  const auto *mode = std::getenv("TWO_MONITORS");
  if (!mode) {
    GTEST_SKIP();
  }
  using namespace std::chrono_literals;
  const auto x = static_cast<std::int16_t>(std::atoi(std::getenv("FIRST_X")));
  input::testing::set_platform_input(platf::input());
  const auto open = [](const char *name, int offset) {
    auto mail = std::make_shared<safe::mail_raw_t>();
    auto stream = input::alloc(mail, "proof", name);
    const input::touch_port_t port {
      {.offset_x = offset, .offset_y = 0, .width = 1280, .height = 720, .logical_width = 1280, .logical_height = 720},
      2560,
      720,
      0.0F,
      0.0F,
      1.0F,
      1.0F,
      2560,
      720,
    };
    mail->event<input::touch_port_t>(mail::touch_port)->raise(port);
    input::prepare_mouse(port);
    return std::pair {mail, stream};
  };
  auto [left_mail, left] = open("left", 0);
  auto [right_mail, right] = open("right", 1280);
  std::this_thread::sleep_for(1s);
  input::testing::send_absolute_mouse_packet(left, x, 200, 1280, 720);
  std::this_thread::sleep_for(500ms);
  if (std::string_view {mode} == "click") {
    input::testing::send_absolute_mouse_packet(right, x, 400, 1280, 720);
    input::testing::send_mouse_button_packet(right, BUTTON_RIGHT, false);
    std::this_thread::sleep_for(100ms);
    input::testing::send_mouse_button_packet(right, BUTTON_RIGHT, true);
  } else {
    input::testing::send_mouse_button_packet(left, BUTTON_RIGHT, false);
    std::this_thread::sleep_for(300ms);
    input::testing::send_absolute_mouse_packet(right, x, 400, 1280, 720);
    std::this_thread::sleep_for(500ms);
    input::testing::send_absolute_mouse_packet(right, x, 500, 1280, 720);
    std::this_thread::sleep_for(100ms);
    input::testing::send_mouse_button_packet(left, BUTTON_RIGHT, true);
  }
  std::this_thread::sleep_for(300ms);
  input::reset(right);
  input::reset(left);
  input::testing::set_platform_input({});
}
