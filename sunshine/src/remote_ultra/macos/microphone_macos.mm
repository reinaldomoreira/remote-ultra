/**
 * @file src/remote_ultra/macos/microphone_macos.mm
 * @brief Virtual microphone on macOS: the BlackHole driver, which the user installs.
 */
// standard includes
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>

// platform includes
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>

// local includes
#include "src/config.h"
#include "src/logging.h"
#include "src/platform/macos/coreaudio_helpers.h"
#include "microphone_macos.h"
#include "src/remote_ultra/microphone.h"

using namespace std::literals;

namespace remote_ultra::microphone {
  namespace {
    constexpr AudioObjectPropertyAddress global(AudioObjectPropertySelector selector) {
      return {selector, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    }

    /**
     * @brief Read a text property of an audio device.
     *
     * @param device Device to ask.
     * @param selector Property to read.
     * @return Its value, or an empty string.
     */
    std::string text_property(AudioObjectID device, AudioObjectPropertySelector selector) {
      const auto address = global(selector);
      CFStringRef value = nullptr;
      UInt32 size = sizeof(value);
      if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &value) != noErr || !value) {
        return {};
      }
      std::array<char, 512> text {};
      CFStringGetCString(value, text.data(), text.size(), kCFStringEncodingUTF8);
      CFRelease(value);
      return text.data();
    }

    std::vector<endpoint_t> list_devices() {
      const auto address = global(kAudioHardwarePropertyDevices);
      UInt32 size = 0;
      if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, nullptr, &size) != noErr) {
        return {};
      }
      std::vector<AudioObjectID> ids(size / sizeof(AudioObjectID));
      if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, ids.data()) != noErr) {
        return {};
      }
      ids.resize(size / sizeof(AudioObjectID));
      std::vector<endpoint_t> devices;
      for (const auto id : ids) {
        const auto name = text_property(id, kAudioObjectPropertyName);
        devices.push_back({text_property(id, kAudioDevicePropertyDeviceUID), name, name});
      }
      return devices;
    }

    std::string default_output() {
      const auto address = global(kAudioHardwarePropertyDefaultOutputDevice);
      AudioObjectID device = kAudioObjectUnknown;
      UInt32 size = sizeof(device);
      if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, &device) != noErr) {
        return {};
      }
      return text_property(device, kAudioDevicePropertyDeviceUID);
    }

    class queue_device_t: public device_t {
    public:
      ~queue_device_t() override {
        if (queue) {
          AudioQueueDispose(queue, true);
        }
      }

      /**
       * @brief Start playing into a device.
       *
       * @param uid Identifier of the device.
       * @return Whether it worked.
       */
      bool open(const std::string &uid) {
        AudioStreamBasicDescription format {};
        format.mSampleRate = SAMPLE_RATE;
        format.mFormatID = kAudioFormatLinearPCM;
        format.mFormatFlags = kAudioFormatFlagsNativeFloatPacked;
        format.mBytesPerPacket = format.mBytesPerFrame = sizeof(float);
        format.mFramesPerPacket = format.mChannelsPerFrame = 1;
        format.mBitsPerChannel = 32;
        auto status = AudioQueueNewOutput(&format, played, this, nullptr, nullptr, 0, &queue);
        if (status == noErr) {
          const auto device = CFStringCreateWithCString(nullptr, uid.c_str(), kCFStringEncodingUTF8);
          status = AudioQueueSetProperty(queue, kAudioQueueProperty_CurrentDevice, &device, sizeof(device));
          CFRelease(device);
        }
        for (std::size_t i = 0; status == noErr && i < BUFFERS; ++i) {
          AudioQueueBufferRef buffer = nullptr;
          status = AudioQueueAllocateBuffer(queue, MAX_FRAME_SAMPLES * sizeof(float), &buffer);
          if (status == noErr) {
            free.push_back(buffer);
          }
        }
        if (status == noErr) {
          status = AudioQueueStart(queue, nullptr);
        }
        if (status != noErr) {
          BOOST_LOG(warning) << "Couldn't play into the virtual microphone: "sv << ca::Status(status);
        }
        return status == noErr;
      }

      bool play(std::span<const float> samples) override {
        AudioQueueBufferRef buffer;
        {
          const std::scoped_lock lock {mutex};
          buffer = free.back();
          free.pop_back();
        }
        std::ranges::copy(samples, static_cast<float *>(buffer->mAudioData));
        buffer->mAudioDataByteSize = static_cast<UInt32>(samples.size_bytes());
        if (AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr) != noErr) {
          return false;
        }
        // Leaves a free buffer for the next call.
        std::unique_lock lock {mutex};
        return changed.wait_for(lock, 1s, [this]() {
          return free.size() >= BUFFERS - 2;
        });
      }

    private:
      static constexpr std::size_t BUFFERS = 3;

      static void played(void *self, AudioQueueRef, AudioQueueBufferRef buffer) {
        auto &device = *static_cast<queue_device_t *>(self);
        const std::scoped_lock lock {device.mutex};
        device.free.push_back(buffer);
        device.changed.notify_all();
      }

      std::mutex mutex;
      std::condition_variable changed;
      std::vector<AudioQueueBufferRef> free;
      AudioQueueRef queue = nullptr;
    };
  }  // namespace

  NSArray *own_audio_process() {
    const auto address = global(kAudioHardwarePropertyTranslatePIDToProcessObject);
    const pid_t pid = getpid();
    AudioObjectID process = kAudioObjectUnknown;
    UInt32 size = sizeof(process);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, sizeof(pid), &pid, &size, &process) != noErr || process == kAudioObjectUnknown) {
      BOOST_LOG(warning) << "Core Audio doesn't know this process: the client may hear its own microphone"sv;
      return @[];
    }
    return @[@(process)];
  }

  opened_t open_device() {
    constexpr std::array wanted {"BlackHole 2ch"sv, "BlackHole"sv};
    const auto devices = list_devices();
    const std::array taken {config::audio.sink, config::audio.virtual_sink, default_output()};
    if (const auto *found = choose(devices, wanted, taken)) {
      auto device = std::make_unique<queue_device_t>();
      if (!device->open(found->id)) {
        BOOST_LOG(warning) << "Couldn't open the virtual microphone "sv << found->name;
        return std::unexpected {"The host couldn't open its virtual microphone. Restart the host and try again."s};
      }
      device->microphone = found->name;
      return device;
    }
    if (choose(devices, wanted, {})) {
      return std::unexpected {"BlackHole already carries the host's own sound, so you would hear yourself. On the host, choose another sound output, or also install BlackHole 16ch."s};
    }
    return std::unexpected {"The host has no virtual microphone. On the host, install BlackHole 2ch (free, existential.audio/blackhole), then try again."s};
  }
}  // namespace remote_ultra::microphone
