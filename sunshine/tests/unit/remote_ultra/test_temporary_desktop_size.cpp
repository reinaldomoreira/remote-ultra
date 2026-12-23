// TEMPORARY proof, driven by tooling/temporary-desktop-size.mjs; dropped before the PR
#include "../../tests_common.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

extern "C" {
#include <moonlight-common-c/src/Limelight.h>
}

#include "src/config.h"
#include "src/globals.h"
#include "src/input.h"
#include "src/platform/common.h"
#include "src/video.h"

// Two real captures and encoders on a sway session; stdin says what the clients do.
TEST(TemporaryDesktopSize, Stream) {
  if (!std::getenv("DESKTOP_SIZE")) {
    GTEST_SKIP();
  }
  config::video.capture = "wlr";
  config::video.encoder = "software";
  auto platform = platf::init();
  ASSERT_TRUE(platform);
  auto input_guard = input::init();
  ASSERT_EQ(video::probe_encoders(), 0);

  auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
  std::array<std::atomic<int>, 2> frames {};
  std::array<std::atomic<int>, 2> key_frames {};
  std::thread counter {[&]() {
    while (auto packet = packets->pop()) {
      const auto session = reinterpret_cast<std::uintptr_t>((*packet).channel_data) - 1;
      ++frames.at(session);
      key_frames.at(session) += (*packet).is_idr();
    }
  }};

  struct client_t {
    safe::mail_t mail = std::make_shared<safe::mail_raw_t>();
    std::shared_ptr<input::input_t> input;
    std::thread capture;
  };

  std::array<client_t, 2> clients;
  for (std::size_t i = 0; i < clients.size(); ++i) {
    auto &client = clients[i];
    const auto output = "HEADLESS-" + std::to_string(i + 1);
    client.input = input::alloc(client.mail, "proof", output);
    video::config_t config {1280, 720, 60, 6000, 4000, 1, 1, 1, 0, 0, 0, 0, output};
    client.capture = std::thread {[&client, config, i]() {
      // Only carried along with the packets: tells the two streams apart
      video::capture(client.mail, config, reinterpret_cast<stream::session_t *>(i + 1));
    }};
  }
  // The test program keeps std::cout to itself
  std::puts("ready");
  std::fflush(stdout);

  for (std::string line; std::getline(std::cin, line);) {
    std::istringstream words {line};
    std::string command;
    int session = 0;
    int x = 0;
    int y = 0;
    words >> command >> session >> x >> y;
    if (command == "frames") {
      std::printf("frames %d %d %d %d\n", frames[0].load(), frames[1].load(), key_frames[0].load(), key_frames[1].load());
      std::fflush(stdout);
      continue;
    }
    auto &client = clients.at(session).input;
    if (command == "move") {
      input::testing::send_absolute_mouse_packet(client, x, y, 1280, 720);
    } else {
      input::testing::send_mouse_button_packet(client, BUTTON_RIGHT, command == "release");
    }
  }

  for (auto &client : clients) {
    client.mail->event<bool>(mail::shutdown)->raise(true);
    client.capture.join();
    input::reset(client.input);
  }
  packets->stop();
  counter.join();
}
