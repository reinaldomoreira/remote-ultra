/**
 * @file tests/unit/remote_ultra/test_encoder_bitrate.cpp
 * @brief Tests for changing the bitrate of a running encoder, without a GPU.
 */

// test includes
#include "../../tests_common.h"

// standard includes
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <random>
#include <utility>
#include <vector>

// local includes
#include <src/globals.h>
#include <src/remote_ultra/adaptive_bitrate.h>
#include <src/video.h>

namespace video {
  std::unique_ptr<platf::encode_device_t> make_encode_device(platf::display_t &display, const encoder_t &encoder, const config_t &config);
  std::unique_ptr<encode_session_t> make_encode_session(platf::display_t *display, const encoder_t &encoder, const config_t &config, int width, int height, std::unique_ptr<platf::encode_device_t> device);
  int encode(int64_t frame_nr, encode_session_t &session, safe::mail_raw_t::queue_t<packet_t> &packets, stream::session_t *channel_data, std::optional<std::chrono::steady_clock::time_point> frame_timestamp);
  void encode_run(int &frame_nr, safe::mail_t mail, img_event_t images, config_t &config, remote_ultra::adaptive_bitrate::replacements_t &replacements, std::shared_ptr<platf::display_t> disp, std::unique_ptr<platf::encode_device_t> encode_device, safe::signal_t &reinit_event, const encoder_t &encoder, stream::session_t *channel_data);
}  // namespace video

namespace {
  using namespace std::chrono_literals;

  constexpr int WIDTH = 320;
  constexpr int HEIGHT = 240;

  /**
   * @brief Black image that reports when the encode loop is done with it.
   */
  struct cpu_img_t: platf::img_t {
    explicit cpu_img_t(std::function<void()> on_release = {}):
        on_release {std::move(on_release)} {
      data = pixels.data();
      width = WIDTH;
      height = HEIGHT;
      pixel_pitch = 4;
      row_pitch = WIDTH * pixel_pitch;
    }

    ~cpu_img_t() override {
      if (on_release) {
        on_release();
      }
    }

    std::vector<std::uint8_t> pixels = std::vector<std::uint8_t>(WIDTH * HEIGHT * 4);
    std::function<void()> on_release;
  };

  class cpu_display_t: public platf::display_t {
  public:
    cpu_display_t() {
      width = env_width = WIDTH;
      height = env_height = HEIGHT;
    }

    platf::capture_e capture(const push_captured_image_cb_t &, const pull_free_image_cb_t &, const std::atomic<bool> *) override {
      return platf::capture_e::ok;
    }

    std::shared_ptr<platf::img_t> alloc_img() override {
      return std::make_shared<cpu_img_t>();
    }

    int dummy_img(platf::img_t *) override {
      return 0;
    }

    std::unique_ptr<platf::avcodec_encode_device_t> make_avcodec_encode_device(platf::pix_fmt_e) override {
      if (replacing) {
        // The deadline only keeps a broken encode loop from hanging the test
        EXPECT_EQ(replacement_allowed.get_future().wait_for(10s), std::future_status::ready);
        replacement_done.set_value_at_thread_exit();
      }
      replacing = true;
      return devices-- > 0 ? std::make_unique<platf::avcodec_encode_device_t>() : nullptr;
    }

    int devices = 2;  ///< How many encode devices can still be made.
    bool replacing = false;  ///< Whether the next device is for a new encoder.
    std::promise<void> replacement_allowed;  ///< Holds back the device of the new encoder.
    std::promise<void> replacement_done;  ///< Set when the thread that makes the new encoder ends.
  };

  video::config_t client_config(int video_format) {
    video::config_t config {};
    config.videoFormat = video_format;
    config.width = WIDTH;
    config.height = HEIGHT;
    config.framerate = 30;
    config.framerateX100 = 3000;
    config.bitrate = 4000;
    config.slicesPerFrame = 1;
    config.numRefFrames = 1;
    config.encoderCscMode = 1;
    return config;
  }

  std::unique_ptr<video::encode_session_t> software_session(cpu_display_t &display, const video::config_t &config) {
    auto device = video::make_encode_device(display, video::software, config);
    return device ? video::make_encode_session(&display, video::software, config, display.width, display.height, std::move(device)) : nullptr;
  }
}  // namespace

namespace {
  /**
   * @brief Fixture for the software encoders, of which MPEG-2 has to be replaced to change its bitrate.
   */
  class SoftwareEncoderTest: public ::testing::Test {
  protected:
    void SetUp() override {
      video::software.h264[video::encoder_t::PASSED] = true;
      video::software.mpeg2[video::encoder_t::PASSED] = true;
    }

    void TearDown() override {
      video::software.h264.capabilities = h264_capabilities;
      video::software.mpeg2.capabilities = mpeg2_capabilities;
    }

    /**
     * @brief Run the encode loop over nine images, with a new bitrate after the third and a new encoder that is ready after the sixth.
     *
     * @param devices How many encode devices the display can make.
     * @return Number of each frame and whether it is an IDR frame.
     */
    std::vector<std::pair<std::int64_t, bool>> run(int devices) {
      const auto display = std::make_shared<cpu_display_t>();
      display->devices = devices;
      const auto mail = std::make_shared<safe::mail_raw_t>();
      const auto bitrate_events = mail->event<int>(mail::ru_bitrate);
      const auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
      const auto images = std::make_shared<video::img_event_t::element_type>();

      // Each image supplies the next one, so the loop never waits
      int shown = 0;
      std::function<void()> next = [&] {
        if (shown == 3) {
          bitrate_events->raise(1000);
        }
        if (shown == 6) {
          display->replacement_allowed.set_value();
          EXPECT_EQ(display->replacement_done.get_future().wait_for(10s), std::future_status::ready);
        }
        if (++shown > 9) {
          images->stop();
        } else {
          images->raise(std::make_shared<cpu_img_t>(next));
        }
      };
      next();

      auto device = video::make_encode_device(*display, video::software, config);
      EXPECT_TRUE(device);
      remote_ultra::adaptive_bitrate::replacements_t replacements {config.bitrate};
      safe::signal_t reinit_event;
      int frame_nr = 1;
      video::encode_run(frame_nr, mail, images, config, replacements, display, std::move(device), reinit_event, video::software, nullptr);

      std::vector<std::pair<std::int64_t, bool>> frames;
      while (packets->peek()) {
        const auto packet = packets->pop();
        frames.emplace_back(packet->frame_index(), packet->is_idr());
      }
      return frames;
    }

    video::config_t config = client_config(video::format_mpeg2);

  private:
    decltype(video::software.h264.capabilities) h264_capabilities = video::software.h264.capabilities;
    decltype(video::software.mpeg2.capabilities) mpeg2_capabilities = video::software.mpeg2.capabilities;
  };

  using frames_t = std::vector<std::pair<std::int64_t, bool>>;
}  // namespace

TEST_F(SoftwareEncoderTest, X264FollowsANewBitrateWithoutAnIdrFrame) {
  cpu_display_t display;
  auto session = software_session(display, client_config(0));
  ASSERT_TRUE(session);

  auto mailbox = std::make_shared<safe::mail_raw_t>();
  auto packets = mailbox->queue<video::packet_t>("video");
  cpu_img_t image;

  std::mt19937 rng {1};
  int frame = 0;
  int idr_frames = 0;
  const auto encode_second = [&] {
    std::size_t bytes = 0;
    for (int i = 0; i < 30; ++i) {
      // Noise, so that the bitrate is what limits the size
      for (auto &pixel : image.pixels) {
        pixel = static_cast<std::uint8_t>(rng());
      }
      EXPECT_EQ(session->convert(image), 0);
      EXPECT_EQ(video::encode(++frame, *session, packets, nullptr, std::nullopt), 0);
      session->request_normal_frame();
      while (packets->peek()) {
        const auto packet = packets->pop();
        bytes += packet->data_size();
        idr_frames += packet->is_idr();
      }
    }
    return bytes;
  };

  encode_second();
  const auto before = encode_second();
  ASSERT_TRUE(session->set_bitrate(1000));
  encode_second();
  const auto after = encode_second();

  ASSERT_TRUE(session->set_bitrate(4000));
  encode_second();
  const auto restored = encode_second();

  EXPECT_LT(after, before / 2);
  EXPECT_GT(restored, before * 3 / 4);
  EXPECT_EQ(idr_frames, 1);
}

TEST_F(SoftwareEncoderTest, Mpeg2KeepsEncodingUntilTheNewEncoderIsReady) {
  EXPECT_EQ(run(2), (frames_t {{1, true}, {2, false}, {3, false}, {4, false}, {5, false}, {6, false}, {7, true}, {8, false}}));
}

TEST_F(SoftwareEncoderTest, Mpeg2KeepsTheOldEncoderWhenANewOneFails) {
  EXPECT_EQ(run(1), (frames_t {{1, true}, {2, false}, {3, false}, {4, false}, {5, false}, {6, false}, {7, false}, {8, false}}));
}

TEST_F(SoftwareEncoderTest, Mpeg2KeepsTheNewBitrateForTheNextDisplay) {
  run(2);
  EXPECT_EQ(config.bitrate, 1000);
}

TEST_F(SoftwareEncoderTest, Mpeg2CannotChangeItsBitrateWhileRunning) {
  cpu_display_t display;
  auto session = software_session(display, client_config(video::format_mpeg2));
  ASSERT_TRUE(session);
  EXPECT_FALSE(session->set_bitrate(1000));
}
