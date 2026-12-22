/**
 * @file tests/unit/remote_ultra/test_encoder_bitrate.cpp
 * @brief Tests for changing the bitrate of a running encoder, without a GPU.
 */

// test includes
#include "../../tests_common.h"

// standard includes
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <vector>

// local includes
#include <src/utility.h>
#include <src/video.h>

#ifdef _WIN32
  // local includes
  #include <src/nvenc/nvenc_base.h>
#endif

namespace video {
  std::unique_ptr<platf::encode_device_t> make_encode_device(platf::display_t &display, const encoder_t &encoder, const config_t &config);
  std::unique_ptr<encode_session_t> make_encode_session(platf::display_t *display, const encoder_t &encoder, const config_t &config, int width, int height, std::unique_ptr<platf::encode_device_t> device);
  int encode(int64_t frame_nr, encode_session_t &session, safe::mail_raw_t::queue_t<packet_t> &packets, stream::session_t *channel_data, std::optional<std::chrono::steady_clock::time_point> frame_timestamp);
}  // namespace video

namespace {
  class cpu_display_t: public platf::display_t {
  public:
    cpu_display_t() {
      width = env_width = 320;
      height = env_height = 240;
    }

    platf::capture_e capture(const push_captured_image_cb_t &, const pull_free_image_cb_t &, const std::atomic<bool> *) override {
      return platf::capture_e::ok;
    }

    std::shared_ptr<platf::img_t> alloc_img() override {
      return {};
    }

    int dummy_img(platf::img_t *) override {
      return 0;
    }

    std::unique_ptr<platf::avcodec_encode_device_t> make_avcodec_encode_device(platf::pix_fmt_e) override {
      return std::make_unique<platf::avcodec_encode_device_t>();
    }
  };

  video::config_t client_config(int video_format) {
    video::config_t config {};
    config.videoFormat = video_format;
    config.width = 320;
    config.height = 240;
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

TEST(EncoderBitrateTests, X264FollowsANewBitrateWithoutAnIdrFrame) {
  cpu_display_t display;
  auto session = software_session(display, client_config(0));
  ASSERT_TRUE(session);

  auto mailbox = std::make_shared<safe::mail_raw_t>();
  auto packets = mailbox->queue<video::packet_t>("video");
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(display.width) * display.height * 4);
  platf::img_t image;
  image.data = pixels.data();
  image.width = display.width;
  image.height = display.height;
  image.pixel_pitch = 4;
  image.row_pitch = display.width * image.pixel_pitch;

  std::mt19937 rng {1};
  int frame = 0;
  int idr_frames = 0;
  const auto encode_second = [&] {
    std::size_t bytes = 0;
    for (int i = 0; i < 30; ++i) {
      // Noise, so that the bitrate is what limits the size
      for (auto &pixel : pixels) {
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

  EXPECT_LT(after, before / 2);
  EXPECT_EQ(idr_frames, 1);
}

TEST(EncoderBitrateTests, AnEncoderThatCannotChangeSaysSo) {
  auto &codec = video::software.mpeg2;
  const auto capabilities = codec.capabilities;
  auto restore = util::fail_guard([&] {
    codec.capabilities = capabilities;
  });
  codec[video::encoder_t::PASSED] = true;

  cpu_display_t display;
  auto session = software_session(display, client_config(video::format_mpeg2));
  ASSERT_TRUE(session);
  EXPECT_FALSE(session->set_bitrate(1000));
}

#ifdef _WIN32
namespace {
  using namespace nvenc_1301;

  struct nvenc_driver_t {
    int dynamic_bitrate = 1;
    NVENCSTATUS status = NV_ENC_SUCCESS;
    int calls = 0;
    std::uint32_t bitrate = 0;
    std::uint32_t vbv = 0;
    std::uint32_t width = 0;
    bool idr = false;
  };

  nvenc_driver_t nvenc_driver;

  /**
   * @brief NVENC encoder on a driver that accepts everything and records reconfigurations.
   */
  class fake_encoder_t: public nvenc_base {
  public:
    fake_encoder_t():
        nvenc_base(NV_ENC_DEVICE_TYPE_DIRECTX) {
      nvenc = std::make_shared<NV_ENCODE_API_FUNCTION_LIST>();
      nvenc->nvEncOpenEncodeSessionEx = [](auto *, void **encoder) {
        *encoder = &nvenc_driver;
        return NV_ENC_SUCCESS;
      };
      nvenc->nvEncGetEncodeGUIDCount = [](auto *, std::uint32_t *count) {
        *count = 1;
        return NV_ENC_SUCCESS;
      };
      nvenc->nvEncGetEncodeGUIDs = [](auto *, GUID *guids, std::uint32_t, std::uint32_t *count) {
        *guids = NV_ENC_CODEC_H264_GUID;
        *count = 1;
        return NV_ENC_SUCCESS;
      };
      nvenc->nvEncGetEncodeCaps = [](auto *, GUID, NV_ENC_CAPS_PARAM *params, int *value) {
        switch (params->capsToQuery) {
          case NV_ENC_CAPS_WIDTH_MAX:
          case NV_ENC_CAPS_HEIGHT_MAX:
            *value = 4096;
            break;
          case NV_ENC_CAPS_SUPPORT_CUSTOM_VBV_BUF_SIZE:
            *value = 1;
            break;
          case NV_ENC_CAPS_SUPPORT_DYN_BITRATE_CHANGE:
            *value = nvenc_driver.dynamic_bitrate;
            break;
          default:
            *value = 0;
        }
        return NV_ENC_SUCCESS;
      };
      nvenc->nvEncGetEncodePresetConfigEx = [](auto *, GUID, GUID, NV_ENC_TUNING_INFO, NV_ENC_PRESET_CONFIG *) {
        return NV_ENC_SUCCESS;
      };
      nvenc->nvEncInitializeEncoder = [](auto *, NV_ENC_INITIALIZE_PARAMS *) {
        return NV_ENC_SUCCESS;
      };
      nvenc->nvEncCreateBitstreamBuffer = [](auto *, NV_ENC_CREATE_BITSTREAM_BUFFER *) {
        return NV_ENC_SUCCESS;
      };
      nvenc->nvEncDestroyEncoder = [](auto *) {
        return NV_ENC_SUCCESS;
      };
      nvenc->nvEncReconfigureEncoder = [](auto *, NV_ENC_RECONFIGURE_PARAMS *params) {
        ++nvenc_driver.calls;
        nvenc_driver.bitrate = params->reInitEncodeParams.encodeConfig->rcParams.averageBitRate;
        nvenc_driver.vbv = params->reInitEncodeParams.encodeConfig->rcParams.vbvBufferSize;
        nvenc_driver.width = params->reInitEncodeParams.encodeWidth;
        nvenc_driver.idr = params->resetEncoder || params->forceIDR;
        return nvenc_driver.status;
      };
    }

    ~fake_encoder_t() override {
      destroy_encoder();
    }

    bool create() {
      const auto config = client_config(0);
      return create_encoder({}, config, video::colorspace_from_client_config(config, false), platf::pix_fmt_e::nv12);
    }

  protected:
    bool init_library() override {
      return true;
    }

    bool create_and_register_input_buffer() override {
      return true;
    }
  };
}  // namespace

TEST(EncoderBitrateTests, NvencReconfiguresWithoutAnIdrFrame) {
  nvenc_driver = {};
  fake_encoder_t encoder;
  ASSERT_TRUE(encoder.create());
  EXPECT_TRUE(encoder.set_bitrate(1000));
  EXPECT_EQ(nvenc_driver.bitrate, 1'000'000U);
  EXPECT_NEAR(nvenc_driver.vbv, 1'000'000 / 30, 1);
  EXPECT_EQ(nvenc_driver.width, 320U);
  EXPECT_FALSE(nvenc_driver.idr);
}

TEST(EncoderBitrateTests, NvencWithoutDynamicBitrateSaysSo) {
  nvenc_driver = {.dynamic_bitrate = 0};
  fake_encoder_t encoder;
  ASSERT_TRUE(encoder.create());
  EXPECT_FALSE(encoder.set_bitrate(1000));
  EXPECT_EQ(nvenc_driver.calls, 0);
}

TEST(EncoderBitrateTests, NvencReportsARejectedBitrate) {
  nvenc_driver = {.status = NV_ENC_ERR_INVALID_PARAM};
  fake_encoder_t encoder;
  ASSERT_TRUE(encoder.create());
  EXPECT_FALSE(encoder.set_bitrate(1000));
}
#endif
