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
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// local includes
#include <src/config.h>
#include <src/globals.h>
#include <src/remote_ultra/adaptive_bitrate.h>
#include <src/remote_ultra/packet_data.h>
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
   * @brief Black image.
   */
  struct cpu_img_t: platf::img_t {
    cpu_img_t() {
      data = pixels.data();
      width = WIDTH;
      height = HEIGHT;
      pixel_pitch = 4;
      row_pitch = WIDTH * pixel_pitch;
    }

    std::vector<std::uint8_t> pixels = std::vector<std::uint8_t>(WIDTH * HEIGHT * 4);
  };

  /**
   * @brief Encode device that notes when its encoder closes. Its frames stay blank.
   */
  struct noted_device_t: video::avcodec_software_encode_device_t {
    noted_device_t(std::string &events, const std::function<void()> &on_convert):
        events {events},
        on_convert {on_convert} {
      hardware = true;  // or the encoder would use a device of its own
    }

    ~noted_device_t() override {
      events += "close ";
    }

    int convert(platf::img_t &) override {
      on_convert();
      return 0;
    }

    void apply_colorspace() override {}

    int set_frame(AVFrame *new_frame, AVBufferRef *) override {
      return avcodec_software_encode_device_t::set_frame(new_frame, nullptr) || av_frame_get_buffer(new_frame, 0);
    }

    std::string &events;
    const std::function<void()> &on_convert;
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
      if (!attempts.empty()) {
        const bool works = attempts.front();
        attempts.erase(attempts.begin());
        events += works ? "make " : "fail ";
        return works ? std::make_unique<noted_device_t>(events, on_convert) : nullptr;
      }
      if (replacing) {
        // The deadline only keeps a broken encode loop from hanging the test
        EXPECT_EQ(replacement_allowed.get_future().wait_for(10s), std::future_status::ready);
        replacement_done.set_value_at_thread_exit();
      }
      replacing = true;
      return devices-- > 0 ? std::make_unique<platf::avcodec_encode_device_t>() : nullptr;
    }

    std::vector<bool> attempts;  ///< Whether each attempt to make an encode device works, instead of the fields below.
    std::string events;  ///< What happened to those devices, in order.
    std::function<void()> on_convert;  ///< Called when one of those devices converts an image.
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
      config::video.minimum_fps_target = minimum_fps_target;
    }

    /**
     * @brief Encode loop on a thread of its own, fed one image at a time.
     */
    struct stream_t {
      /**
       * @brief Start the encode loop.
       *
       * @param config Video configuration, whose bitrate the loop changes.
       * @param devices How many encode devices the display can make.
       */
      stream_t(video::config_t &config, int devices):
          config {config} {
        display->devices = devices;
        while (packets->peek()) {
          packets->pop();
        }
        loop = std::jthread {[this] {
          auto device = video::make_encode_device(*display, video::software, this->config);
          int frame_nr = 1;
          video::encode_run(frame_nr, mail, images, this->config, replacements, display, std::move(device), reinit_event, video::software, nullptr);
        }};
      }

      ~stream_t() {
        stop();
      }

      void stop() {
        images->stop();
        if (loop.joinable()) {
          loop.join();
        }
      }

      /**
       * @brief Wait for the next frame.
       *
       * @return Its number and whether it is an IDR frame, or zero after ten seconds, which only keep a broken loop from hanging the test.
       */
      std::pair<std::int64_t, bool> next_frame() {
        const auto packet = packets->pop(10s);
        return packet ? std::pair {packet->frame_index(), packet->is_idr()} : std::pair {std::int64_t {}, false};
      }

      /**
       * @brief Let the display make the device of the new encoder, and wait for that encoder.
       */
      void finish_replacement() {
        display->replacement_allowed.set_value();
        EXPECT_EQ(display->replacement_done.get_future().wait_for(10s), std::future_status::ready);
      }

      video::config_t &config;
      std::shared_ptr<cpu_display_t> display = std::make_shared<cpu_display_t>();
      safe::mail_t mail = std::make_shared<safe::mail_raw_t>();
      safe::mail_raw_t::event_t<int> bitrate_events = mail->event<int>(mail::ru_bitrate);
      safe::mail_raw_t::queue_t<video::packet_t> packets = mail::man->queue<video::packet_t>(mail::video_packets);
      video::img_event_t images = std::make_shared<video::img_event_t::element_type>();
      remote_ultra::adaptive_bitrate::replacements_t replacements {config.bitrate};
      safe::signal_t reinit_event;
      std::jthread loop;
    };

    /**
     * @brief Run the encode loop over eight images, with a new bitrate after the third and a new encoder that is ready after the sixth.
     *
     * @param devices How many encode devices the display can make.
     * @return Number of each frame and whether it is an IDR frame.
     */
    std::vector<std::pair<std::int64_t, bool>> run(int devices) {
      // No frame without a new image
      config::video.minimum_fps_target = 0.01;
      stream_t stream {config, devices};
      std::vector<std::pair<std::int64_t, bool>> frames;
      for (int shown = 1; shown <= 8; ++shown) {
        stream.images->raise(std::make_shared<cpu_img_t>());
        frames.emplace_back(stream.next_frame());
        if (shown == 3) {
          stream.bitrate_events->raise(1000);
        }
        if (shown == 6) {
          stream.finish_replacement();
        }
      }
      return frames;
    }

    /**
     * @brief Change the bitrate after the first of three images, on a device that is bound to the thread of the encode loop.
     *
     * @param attempts Whether each attempt to make an encode device works.
     * @return What happened to the devices, and the frames until the loop ended.
     */
    std::pair<std::string, std::vector<std::pair<std::int64_t, bool>>> run_bound(std::vector<bool> attempts) {
      config::video.minimum_fps_target = 0.01;
      // The pointer is to const, the object is not
      auto &device_type = const_cast<video::encoder_platform_formats_t &>(*video::software.platform_formats).dev_type;
      const auto restore = util::fail_guard([&device_type, before = device_type] {
        device_type = before;
      });
      device_type = platf::mem_type_e::vaapi;

      const auto display = std::make_shared<cpu_display_t>();
      display->attempts = std::move(attempts);
      auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
      while (packets->peek()) {
        packets->pop();
      }
      auto images = std::make_shared<video::img_event_t::element_type>();
      auto mail = std::make_shared<safe::mail_raw_t>();
      auto bitrate_events = mail->event<int>(mail::ru_bitrate);
      // From within the loop, so that it always sees the new bitrate before the second image. The dummy image comes first.
      display->on_convert = [&bitrate_events, converted = 0]() mutable {
        if (++converted == 2) {
          bitrate_events->raise(1000);
        }
      };
      remote_ultra::adaptive_bitrate::replacements_t replacements {config.bitrate};
      safe::signal_t reinit_event;
      std::promise<void> ended;
      auto has_ended = ended.get_future();
      std::jthread loop {[&] {
        int frame_nr = 1;
        video::encode_run(frame_nr, mail, images, config, replacements, display, video::make_encode_device(*display, video::software, config), reinit_event, video::software, nullptr);
        ended.set_value();
      }};

      std::vector<std::pair<std::int64_t, bool>> frames;
      for (int shown = 1; shown <= 3; ++shown) {
        images->raise(std::make_shared<cpu_img_t>());
        video::packet_t packet;
        // The limit only keeps a broken loop from hanging the test
        for (int i = 0; i < 1000 && !packet && has_ended.wait_for(0s) != std::future_status::ready; ++i) {
          if (auto next = packets->pop(10ms)) {
            packet = std::move(next);
          }
        }
        if (!packet) {
          break;
        }
        frames.emplace_back(packet->frame_index(), packet->is_idr());
      }
      images->stop();
      loop.join();
      return {display->events, frames};
    }

    video::config_t config = client_config(video::format_mpeg2);

  private:
    decltype(video::software.h264.capabilities) h264_capabilities = video::software.h264.capabilities;
    decltype(video::software.mpeg2.capabilities) mpeg2_capabilities = video::software.mpeg2.capabilities;
    double minimum_fps_target = config::video.minimum_fps_target;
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

TEST_F(SoftwareEncoderTest, QueuedPacketsKeepTheirReplacementsWithoutTheEncoder) {
  video::software.h264[video::encoder_t::VUI_PARAMETERS] = false;  // Rewrites the SPS
  cpu_display_t display;
  auto session = software_session(display, client_config(0));
  ASSERT_TRUE(session);

  auto packets = std::make_shared<safe::mail_raw_t>()->queue<video::packet_t>("video");
  cpu_img_t image;
  ASSERT_EQ(session->convert(image), 0);
  ASSERT_EQ(video::encode(1, *session, packets, nullptr, std::nullopt), 0);
  const auto packet = packets->pop(0ms);
  ASSERT_TRUE(packet);
  session.reset();

  ASSERT_TRUE(packet->replacements);
  ASSERT_EQ(packet->replacements.use_count(), 1);
  ASSERT_EQ(packet->replacements->size(), 1);
  const std::string_view payload {reinterpret_cast<const char *>(packet->data()), packet->data_size()};
  const auto &sps = packet->replacements->front();
  EXPECT_FALSE(sps.old.empty());
  EXPECT_NE(payload.find(sps.old), std::string_view::npos);
}

TEST(PacketDataTest, LeavesTheEncodersBuffer) {
  std::string encoder_buffer = "frame";
  bool freed = false;
  video::packet_raw_avcodec owner;
  auto *packet = owner.av_packet;
  packet->buf = av_buffer_create(reinterpret_cast<std::uint8_t *>(encoder_buffer.data()), encoder_buffer.size(), [](void *opaque, std::uint8_t *) {
    *static_cast<bool *>(opaque) = true;
  }, &freed, 0);
  packet->data = packet->buf->data;
  packet->size = static_cast<int>(encoder_buffer.size());

  ASSERT_EQ(remote_ultra::own_packet_data(*packet), 0);
  EXPECT_TRUE(freed);
  encoder_buffer.assign(encoder_buffer.size(), 'x');
  EXPECT_EQ(std::string_view(reinterpret_cast<const char *>(packet->data), packet->size), "frame");
}

TEST_F(SoftwareEncoderTest, Mpeg2KeepsEncodingUntilTheNewEncoderIsReady) {
  EXPECT_EQ(run(2), (frames_t {{1, true}, {2, false}, {3, false}, {4, false}, {5, false}, {6, false}, {7, true}, {8, false}}));
}

#if defined(_WIN32) || defined(__APPLE__)
TEST_F(SoftwareEncoderTest, Mpeg2ReplacesTheEncoderOnAStaticScreen) {
  config::video.minimum_fps_target = 20;
  stream_t stream {config, 2};
  stream.images->raise(std::make_shared<cpu_img_t>());
  EXPECT_TRUE(stream.next_frame().second);

  stream.bitrate_events->raise(1000);
  stream.finish_replacement();

  // The old encoder may repeat the image a few times first
  std::pair<std::int64_t, bool> frame;
  do {
    frame = stream.next_frame();
  } while (frame.first && !frame.second);
  EXPECT_TRUE(frame.second);
  EXPECT_LT(frame.first, 600) << "an IDR frame of the old encoder";
}

TEST_F(SoftwareEncoderTest, Mpeg2ReleasesTheImageAndTheDisplayWhenTheStreamEnds) {
  config::video.minimum_fps_target = 20;
  stream_t stream {config, 2};
  auto image = std::make_shared<cpu_img_t>();
  stream.images->raise(image);
  stream.next_frame();
  stream.bitrate_events->raise(1000);
  stream.finish_replacement();
  stream.stop();

  EXPECT_EQ(image.use_count(), 1);
  EXPECT_EQ(stream.display.use_count(), 1);
}
#endif

TEST_F(SoftwareEncoderTest, Mpeg2KeepsTheOldEncoderWhenANewOneFails) {
  EXPECT_EQ(run(1), (frames_t {{1, true}, {2, false}, {3, false}, {4, false}, {5, false}, {6, false}, {7, false}, {8, false}}));
}

TEST_F(SoftwareEncoderTest, ClosesAnEncoderBoundToTheThreadBeforeMakingTheNext) {
  const auto [events, frames] = run_bound({true, true});
  EXPECT_EQ(events, "make close make close ");
  EXPECT_EQ(frames, (frames_t {{1, true}, {2, true}, {3, false}}));
}

TEST_F(SoftwareEncoderTest, MakesTheOldEncoderAgainWhenTheNextOneFails) {
  const auto [events, frames] = run_bound({true, false, true});
  EXPECT_EQ(events, "make close fail make close ");
  EXPECT_EQ(frames, (frames_t {{1, true}, {2, true}, {3, false}}));
}

TEST_F(SoftwareEncoderTest, EndsTheEncodeLoopWhenNoEncoderCanBeMadeAgain) {
  const auto [events, frames] = run_bound({true, false, false});
  EXPECT_EQ(events, "make close fail fail ");
  EXPECT_EQ(frames, (frames_t {{1, true}}));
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
