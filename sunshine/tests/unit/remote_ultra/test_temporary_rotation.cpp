// TEMPORARY proof, driven by tooling/temporary-rotation.mjs; dropped before the PR
#ifdef __linux__
#include "../../tests_common.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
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
#include "src/remote_ultra/virtual_display.h"
#include "src/video.h"

// A real capture and encoder; stdin says what the client does.
TEST(TemporaryRotation, Stream) {
  const auto *const capture = std::getenv("ROTATION_CAPTURE");
  if (!capture) {
    GTEST_SKIP();
  }
  config::video.capture = capture;
  config::video.encoder = "software";
  auto platform = platf::init();
  ASSERT_TRUE(platform);
  auto input_guard = input::init();
  ASSERT_EQ(video::probe_encoders(), 0);

  auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
  std::atomic<int> frames = 0;
  std::mutex mutex;
  std::ofstream file;
  std::thread counter {[&]() {
    while (auto packet = packets->pop()) {
      ++frames;
      const std::scoped_lock lock {mutex};
      if (file.is_open()) {
        std::string_view data {(const char *) (*packet).data(), (*packet).data_size()};
        file.write(data.data(), data.size());
        file.flush();
      }
    }
  }};

  safe::mail_t mail;
  std::shared_ptr<input::input_t> client;
  std::thread stream;
  const auto stop = [&]() {
    if (stream.joinable()) {
      mail->event<bool>(mail::shutdown)->raise(true);
      stream.join();
      input::reset(client);
      client.reset();
    }
  };
  int width = 0;
  int height = 0;
  const auto monitors = remote_ultra::virtual_display::make_backend();
  std::unique_ptr<remote_ultra::virtual_display::monitor_t> added;
  dprintf(3, "ready\n");

  for (std::string line; std::getline(std::cin, line);) {
    std::istringstream words {line};
    std::string command;
    words >> command;
    if (command == "start") {
      std::string output;
      std::string path;
      words >> output >> width >> height >> path;
      {
        const std::scoped_lock lock {mutex};
        file.close();
        file.open(path, std::ios::binary | std::ios::trunc);
      }
      mail = std::make_shared<safe::mail_raw_t>();
      client = input::alloc(mail, "proof", output);
      video::config_t config {width, height, 60, 6000, 4000, 1, 1, 1, 0, 0, 0, 0, output};
      stream = std::thread {[mail, config]() {
        video::capture(mail, config, nullptr);
      }};
    } else if (command == "add") {
      auto monitor = monitors->create({.id = 7, .width = 1920, .height = 1080, .refresh_mhz = 60000});
      if (monitor) {
        added = std::move(*monitor);
      } else {
        dprintf(3, "could not add: %s\n", monitor.error().c_str());
      }
    } else if (command == "remove") {
      added.reset();
    } else if (command == "stop") {
      stop();
    } else if (command == "record") { // from the next key frame on
      std::string path;
      words >> path;
      {
        const std::scoped_lock lock {mutex};
        file.close();
        file.open(path, std::ios::binary | std::ios::trunc);
      }
      mail->event<bool>(mail::idr)->raise(true);
    } else if (command == "frames") {
      dprintf(3, "frames %d\n", frames.load());
      continue;
    } else if (command == "move") {
      int x = 0;
      int y = 0;
      words >> x >> y;
      input::testing::send_absolute_mouse_packet(client, x, y, width, height);
    } else {
      input::testing::send_mouse_button_packet(client, BUTTON_RIGHT, command == "release");
    }
    dprintf(3, "done\n");
  }
  stop();
  packets->stop();
  counter.join();
}
#endif
