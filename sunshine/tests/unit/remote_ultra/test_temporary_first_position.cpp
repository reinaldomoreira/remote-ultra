// TEMPORARY proof, run by tooling/temporary-first-position.mjs; dropped before the PR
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

TEST(TemporaryFirstPosition, Stream) {
  const auto *mode = std::getenv("FIRST_POSITION");
  if (!mode) {
    GTEST_SKIP();
  }
  using namespace std::chrono_literals;
  const auto x = static_cast<std::int16_t>(std::atoi(std::getenv("FIRST_X")));
  input::testing::set_platform_input(platf::input());
  auto mail = std::make_shared<safe::mail_raw_t>();
  auto stream = input::alloc(mail, "proof");
  std::this_thread::sleep_for(300ms);
  const input::touch_port_t port {
    {.offset_x = 0, .offset_y = 0, .width = 1280, .height = 720, .logical_width = 1280, .logical_height = 720},
    1280,
    720,
    0.0F,
    0.0F,
    1.0F,
    1.0F,
    1280,
    720,
  };
  mail->event<input::touch_port_t>(mail::touch_port)->raise(port);
  if (std::string_view {mode} == "prepared") {
    input::prepare_mouse(port);
  }
  std::this_thread::sleep_for(1s);  // the client shows the picture, then its user taps
  input::testing::send_absolute_mouse_packet(stream, x, 200, 1280, 720);
  input::testing::send_mouse_button_packet(stream, BUTTON_LEFT, false);
  std::this_thread::sleep_for(700ms);
  input::testing::send_absolute_mouse_packet(stream, x, 500, 1280, 720);
  std::this_thread::sleep_for(300ms);
  input::reset(stream);
  input::testing::set_platform_input({});
}
