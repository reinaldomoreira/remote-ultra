/**
 * @file tests/unit/remote_ultra/test_microphone_windows.cpp
 * @brief Test src/remote_ultra/windows/microphone_windows.cpp against two sound cards that are there for the tests alone.
 */
#ifdef _WIN32

  // test includes
  #include "../../tests_common.h"

  // standard includes
  #include <algorithm>
  #include <cmath>
  #include <cstdlib>
  #include <numbers>

  // platform includes
  #include <winsock2.h>
  #include <Audioclient.h>
  #include <mmdeviceapi.h>

  // local includes
  #include <src/remote_ultra/microphone.h>
  #include <src/utility.h>

namespace {
  using namespace remote_ultra::microphone;

  constexpr PROPERTYKEY DESCRIPTION {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
  constexpr int TONE_HZ = 400;

  template<class T>
  void release(T *object) {
    object->Release();
  }

  template<class T>
  using com_t = util::safe_ptr<T, release<T>>;

  /**
   * @brief Gives a sound card the name of a virtual cable, and its own name back at the end.
   */
  class renamed_t {
  public:
    explicit renamed_t(IMMDevice *device) {
      PropVariantInit(&own);
      if (SUCCEEDED(device->OpenPropertyStore(STGM_READWRITE, &properties)) && SUCCEEDED(properties->GetValue(DESCRIPTION, &own))) {
        PROPVARIANT name;
        PropVariantInit(&name);
        name.vt = VT_LPWSTR;
        name.pwszVal = const_cast<LPWSTR>(L"CABLE Input");  // only read
        done = SUCCEEDED(properties->SetValue(DESCRIPTION, name)) && SUCCEEDED(properties->Commit());
      }
    }

    ~renamed_t() {
      if (done) {
        properties->SetValue(DESCRIPTION, own);
        properties->Commit();
      }
      PropVariantClear(&own);
    }

    renamed_t(const renamed_t &) = delete;
    renamed_t &operator=(const renamed_t &) = delete;

    bool done = false;

  private:
    com_t<IPropertyStore> properties;
    PROPVARIANT own;
  };

  /**
   * @brief Records what a sound card plays.
   */
  class recorder_t {
  public:
    bool open(IMMDevice *device) {
      WAVEFORMATEX format {};
      format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
      format.nChannels = 2;
      format.nSamplesPerSec = SAMPLE_RATE;
      format.wBitsPerSample = 32;
      format.nBlockAlign = 2 * sizeof(float);
      format.nAvgBytesPerSec = SAMPLE_RATE * format.nBlockAlign;
      return SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client))) &&
             SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 10'000'000, 0, &format, nullptr)) &&
             SUCCEEDED(client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&capture))) &&
             SUCCEEDED(client->Start());
    }

    /**
     * @brief Take what was played since the last call.
     */
    void read() {
      BYTE *data = nullptr;
      UINT32 frames = 0;
      DWORD flags = 0;
      while (SUCCEEDED(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr)) && frames) {
        const auto *samples = reinterpret_cast<const float *>(data);
        for (UINT32 i = 0; i < frames; ++i) {
          for (int channel = 0; channel < 2; ++channel) {
            channels[channel].push_back(flags & AUDCLNT_BUFFERFLAGS_SILENT ? 0 : samples[2 * i + channel]);
          }
        }
        capture->ReleaseBuffer(frames);
      }
    }

    std::array<std::vector<float>, 2> channels;

  private:
    com_t<IAudioClient> client;
    com_t<IAudioCaptureClient> capture;
  };

  /**
   * @brief Measure the tone in one packet's length of sound.
   *
   * @param samples FRAME_SAMPLES samples: whole periods of the tone.
   * @return Its amplitude.
   */
  double amplitude(const float *samples) {
    double sin = 0;
    double cos = 0;
    for (int i = 0; i < FRAME_SAMPLES; ++i) {
      const auto angle = 2 * std::numbers::pi * TONE_HZ * i / SAMPLE_RATE;
      sin += samples[i] * std::sin(angle);
      cos += samples[i] * std::cos(angle);
    }
    return 2 * std::hypot(sin, cos) / FRAME_SAMPLES;
  }

  class MicrophoneWindowsTest: public testing::Test {
  protected:
    void SetUp() override {
      if (!std::getenv("REMOTE_ULTRA_TEST_SOUND_CARDS")) {
        GTEST_SKIP() << "Set REMOTE_ULTRA_TEST_SOUND_CARDS where two sound cards are for the tests alone";
      }
      com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
      com_t<IMMDeviceEnumerator> devices;
      com_t<IMMDeviceCollection> outputs;
      UINT count = 0;
      ASSERT_TRUE(SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))));
      ASSERT_TRUE(SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &speakers)));
      ASSERT_TRUE(SUCCEEDED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &outputs)) && SUCCEEDED(outputs->GetCount(&count)));
      ASSERT_EQ(count, 2);
      ASSERT_TRUE(SUCCEEDED(outputs->Item(0, &cable)));
      if (id(cable.get()) == id(speakers.get())) {
        cable.reset();
        ASSERT_TRUE(SUCCEEDED(outputs->Item(1, &cable)));
      }
    }

    void TearDown() override {
      cable.reset();
      speakers.reset();
      if (com) {
        CoUninitialize();
      }
    }

    static std::wstring id(IMMDevice *device) {
      LPWSTR text = nullptr;
      device->GetId(&text);
      std::wstring id {text ? text : L""};
      CoTaskMemFree(text);
      return id;
    }

    bool com = false;
    com_t<IMMDevice> speakers;  ///< The default output.
    com_t<IMMDevice> cable;  ///< The other one.
  };
}  // namespace

TEST_F(MicrophoneWindowsTest, SoundReachesTheVirtualCableWithoutGaps) {
  const renamed_t renamed {cable.get()};
  ASSERT_TRUE(renamed.done);
  const auto device = open_device();
  ASSERT_TRUE(device) << device.error();
  recorder_t recorder;
  ASSERT_TRUE(recorder.open(cable.get()));

  std::vector<float> tone(FRAME_SAMPLES);
  for (int i = 0; i < FRAME_SAMPLES; ++i) {
    tone[i] = static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * TONE_HZ * i / SAMPLE_RATE));
  }
  // The device paces this loop: 500 frames are ten seconds.
  for (int frame = 0; frame < 500; ++frame) {
    ASSERT_TRUE((*device)->play(tone));
    recorder.read();
  }

  for (const auto &samples : recorder.channels) {
    ASSERT_GT(samples.size(), 450 * FRAME_SAMPLES);
    std::size_t missing = 0;
    std::size_t windows = 0;
    for (std::size_t start = SAMPLE_RATE / 2; start + FRAME_SAMPLES <= samples.size(); start += FRAME_SAMPLES) {
      ++windows;
      missing += std::abs(amplitude(&samples[start]) - 0.5) > 0.05;
    }
    EXPECT_LE(missing, windows / 20) << "of " << windows;
  }
}

TEST_F(MicrophoneWindowsTest, CableThatCarriesTheHostsSoundIsRefused) {
  const renamed_t renamed {speakers.get()};
  ASSERT_TRUE(renamed.done);
  const auto device = open_device();
  ASSERT_FALSE(device);
  EXPECT_NE(device.error().find("already carries the host's own sound"), std::string::npos);
}

TEST_F(MicrophoneWindowsTest, HostWithoutCableSaysWhatToInstall) {
  const auto device = open_device();
  ASSERT_FALSE(device);
  EXPECT_NE(device.error().find("install Steam, or VB-CABLE"), std::string::npos);
}

#endif
