/**
 * @file tests/unit/remote_ultra/test_microphone_linux.cpp
 * @brief Test src/remote_ultra/linux/microphone_linux.cpp against a sound server that is there for the tests alone.
 */
#ifdef __linux__

  // test includes
  #include "../../tests_common.h"

  // standard includes
  #include <algorithm>
  #include <atomic>
  #include <cmath>
  #include <csignal>
  #include <cstdlib>
  #include <thread>

  // lib includes
  #include <pulse/simple.h>

  // local includes
  #include <src/remote_ultra/microphone.h>

namespace {
  using namespace remote_ultra::microphone;

  /**
   * @brief Record from the virtual microphone as an app does.
   *
   * @return Loudest sample of one second, or -1 when there is no such microphone.
   */
  float record() {
    const pa_sample_spec format {PA_SAMPLE_FLOAT32NE, SAMPLE_RATE, 1};
    const std::unique_ptr<pa_simple, decltype(&pa_simple_free)> stream {pa_simple_new(nullptr, "test", PA_STREAM_RECORD, "remote-ultra-microphone", "test", &format, nullptr, nullptr, nullptr), pa_simple_free};
    std::vector<float> samples(SAMPLE_RATE);
    if (!stream || pa_simple_read(stream.get(), samples.data(), samples.size() * sizeof(float), nullptr) < 0) {
      return -1;
    }
    return *std::ranges::max_element(samples);
  }

  /**
   * @brief Play a tone while an app records from the microphone.
   *
   * @return Loudest sample the app heard, or what record() answers without a microphone.
   */
  float play_and_record(device_t &device) {
    std::atomic<float> loudest = -2;
    std::jthread app {[&loudest]() {
      loudest = record();
    }};
    std::vector<float> tone(FRAME_SAMPLES);
    for (int i = 0; i < FRAME_SAMPLES; ++i) {
      tone[i] = 0.5F * std::sin(static_cast<float>(i) * 0.0523599F);  // 400 Hz, whole periods
    }
    // The device paces this loop: 500 frames are ten seconds.
    for (int frame = 0; frame < 500 && loudest == -2; ++frame) {
      EXPECT_TRUE(device.play(tone));
    }
    app.join();
    return loudest;
  }

  /**
   * @brief Be a host that is killed while its microphone is on.
   */
  void open_and_die() {
    const auto device = open_device();
    std::raise(device ? SIGKILL : SIGTERM);
  }

  /**
   * @brief Fixture for a second process, a fresh one: PulseAudio refuses to work in a fork. Not BaseTest, which already holds stderr.
   */
  class MicrophoneLinuxKillTest: public testing::Test {
  protected:
    void SetUp() override {
      GTEST_FLAG_SET(death_test_style, "threadsafe");
    }

    void TearDown() override {
      GTEST_FLAG_SET(death_test_style, saved_style_);
    }

  private:
    std::string saved_style_ = GTEST_FLAG_GET(death_test_style);
  };
}  // namespace

TEST(MicrophoneLinuxTest, AppsRecordWhatIsPlayedWhileTheDeviceIsOpen) {
  if (!std::getenv("REMOTE_ULTRA_TEST_PULSE")) {
    GTEST_SKIP() << "Set REMOTE_ULTRA_TEST_PULSE where the sound server is for the tests alone";
  }
  {
    const auto device = open_device();
    ASSERT_TRUE(device) << device.error();
    EXPECT_NEAR(play_and_record(**device), 0.5F, 0.1F);
  }
  EXPECT_EQ(record(), -1) << "the microphone must go away with the device";
}

TEST_F(MicrophoneLinuxKillTest, MicrophoneOfAKilledHostIsReplaced) {
  if (!std::getenv("REMOTE_ULTRA_TEST_PULSE")) {
    GTEST_SKIP() << "Set REMOTE_ULTRA_TEST_PULSE where the sound server is for the tests alone";
  }
  EXPECT_EXIT(open_and_die(), testing::KilledBySignal(SIGKILL), "");
  {
    const auto device = open_device();
    ASSERT_TRUE(device) << device.error();
    EXPECT_NEAR(play_and_record(**device), 0.5F, 0.1F);
  }
  EXPECT_EQ(record(), -1) << "nothing of the killed host may be left";
}

#endif
