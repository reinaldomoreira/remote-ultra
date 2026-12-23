/**
 * @file tests/unit/remote_ultra/test_nvenc_bitrate.cpp
 * @brief Tests for changing the bitrate of a running NVENC encoder, with a fake SDK 13.1 driver.
 */

#ifdef _WIN32
  // test includes
  #include "../../tests_common.h"

  // standard includes
  #include <cstdint>
  #include <memory>

  // local includes
  #include <src/nvenc/nvenc_base.h>
  #include <src/video.h>

namespace {
  using namespace nvenc_1301;

  struct nvenc_driver_t {
    int dynamic_bitrate = 1;
    NVENCSTATUS status = NV_ENC_SUCCESS;
    int calls = 0;
    bool version = false;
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
        nvenc_driver.version = params->version == NV_ENC_RECONFIGURE_PARAMS_VER && params->reInitEncodeParams.version == NV_ENC_INITIALIZE_PARAMS_VER && params->reInitEncodeParams.encodeConfig->version == NV_ENC_CONFIG_VER;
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
      video::config_t config {};
      config.width = 320;
      config.height = 240;
      config.framerate = 30;
      config.framerateX100 = 3000;
      config.bitrate = 4000;
      config.slicesPerFrame = 1;
      config.numRefFrames = 1;
      config.encoderCscMode = 1;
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

TEST(NvencBitrateTests, ReconfiguresWithoutAnIdrFrame) {
  nvenc_driver = {};
  fake_encoder_t encoder;
  ASSERT_TRUE(encoder.create());
  EXPECT_TRUE(encoder.set_bitrate(1000));
  EXPECT_EQ(nvenc_driver.bitrate, 1'000'000U);
  EXPECT_NEAR(nvenc_driver.vbv, 1'000'000 / 30, 1);
  EXPECT_EQ(nvenc_driver.width, 320U);
  EXPECT_TRUE(nvenc_driver.version);
  EXPECT_FALSE(nvenc_driver.idr);
}

TEST(NvencBitrateTests, RaisesTheBitrateAgain) {
  nvenc_driver = {};
  fake_encoder_t encoder;
  ASSERT_TRUE(encoder.create());
  ASSERT_TRUE(encoder.set_bitrate(1000));
  EXPECT_TRUE(encoder.set_bitrate(4000));
  EXPECT_EQ(nvenc_driver.bitrate, 4'000'000U);
  EXPECT_NEAR(nvenc_driver.vbv, 4'000'000 / 30, 4);
}

TEST(NvencBitrateTests, WithoutDynamicBitrateSaysSo) {
  nvenc_driver = {.dynamic_bitrate = 0};
  fake_encoder_t encoder;
  ASSERT_TRUE(encoder.create());
  EXPECT_FALSE(encoder.set_bitrate(1000));
  EXPECT_EQ(nvenc_driver.calls, 0);
}

TEST(NvencBitrateTests, ReportsARejectedBitrate) {
  nvenc_driver = {.status = NV_ENC_ERR_INVALID_PARAM};
  fake_encoder_t encoder;
  ASSERT_TRUE(encoder.create());
  EXPECT_FALSE(encoder.set_bitrate(1000));
}
#endif
