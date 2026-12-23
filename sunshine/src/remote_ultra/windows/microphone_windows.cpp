/**
 * @file src/remote_ultra/windows/microphone_windows.cpp
 * @brief Virtual microphone on Windows: Steam's driver, or VB-CABLE.
 */
#define INITGUID

// standard includes
#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

// platform includes
#include <winsock2.h>
#include <Audioclient.h>
#include <mmdeviceapi.h>
#include <newdev.h>

// local includes
#include "src/config.h"
#include "src/logging.h"
#include "src/platform/windows/utf_utils.h"
#include "src/remote_ultra/microphone.h"
#include "src/utility.h"

// Must be the last included file
// clang-format off
#include "src/platform/windows/PolicyConfig.h"
// clang-format on

using namespace std::literals;

namespace remote_ultra::microphone {
  namespace {
    constexpr PROPERTYKEY FRIENDLY_NAME {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    constexpr PROPERTYKEY ADAPTER_NAME {{0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};
    constexpr std::array WANTED {"Steam Streaming Microphone"sv, "CABLE Input"sv, "VB-Audio Virtual Cable"sv};

    template<class T>
    void release(T *object) {
      object->Release();
    }

    template<class T>
    using com_t = util::safe_ptr<T, release<T>>;

    /**
     * @brief COM on the playback thread.
     */
    struct com_scope_t {
      com_scope_t() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      }

      ~com_scope_t() {
        CoUninitialize();
      }

      com_scope_t(const com_scope_t &) = delete;
      com_scope_t &operator=(const com_scope_t &) = delete;
    };

    std::string text_property(IPropertyStore *properties, const PROPERTYKEY &key) {
      PROPVARIANT value;
      PropVariantInit(&value);
      std::string text;
      if (SUCCEEDED(properties->GetValue(key, &value)) && value.vt == VT_LPWSTR) {
        text = utf_utils::to_utf8(value.pwszVal);
      }
      PropVariantClear(&value);
      return text;
    }

    std::wstring device_id(IMMDevice *device) {
      LPWSTR text = nullptr;
      if (FAILED(device->GetId(&text))) {
        return {};
      }
      std::wstring id {text};
      CoTaskMemFree(text);
      return id;
    }

    std::wstring default_device(IMMDeviceEnumerator *devices, EDataFlow flow, ERole role) {
      com_t<IMMDevice> device;
      return SUCCEEDED(devices->GetDefaultAudioEndpoint(flow, role, &device)) ? device_id(device.get()) : std::wstring {};
    }

    std::vector<endpoint_t> list_devices(IMMDeviceEnumerator *devices, EDataFlow flow) {
      com_t<IMMDeviceCollection> collection;
      UINT count = 0;
      if (FAILED(devices->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)) || FAILED(collection->GetCount(&count))) {
        return {};
      }
      std::vector<endpoint_t> endpoints;
      for (UINT i = 0; i < count; ++i) {
        com_t<IMMDevice> device;
        com_t<IPropertyStore> properties;
        if (SUCCEEDED(collection->Item(i, &device)) && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))) {
          endpoints.push_back({utf_utils::to_utf8(device_id(device.get())), text_property(properties.get(), FRIENDLY_NAME), text_property(properties.get(), ADAPTER_NAME)});
        }
      }
      return endpoints;
    }

    /**
     * @brief Install the microphone driver that came with the user's Steam, keeping the default devices. Tries once per process.
     *
     * @param devices Audio devices.
     * @return Whether it was installed.
     */
    bool install_steam_driver([[maybe_unused]] IMMDeviceEnumerator *devices) {
#ifdef _M_AMD64
      const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> newdev {LoadLibraryExW(L"newdev.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), FreeLibrary};
      const auto install = newdev ? reinterpret_cast<decltype(DiInstallDriverW) *>(GetProcAddress(newdev.get(), "DiInstallDriverW")) : nullptr;
      std::array<WCHAR, MAX_PATH> path {};
      ExpandEnvironmentStringsW(LR"(%CommonProgramFiles(x86)%\Steam\drivers\Windows10\x64\SteamStreamingMicrophone.inf)", path.data(), static_cast<DWORD>(path.size()));
      if (!install || GetFileAttributesW(path.data()) == INVALID_FILE_ATTRIBUTES) {
        return false;
      }

      // Only the playback thread gets here.
      static bool tried = false;
      if (std::exchange(tried, true)) {
        return false;
      }

      struct default_t {
        EDataFlow flow;
        ERole role;
        std::wstring id;
      };

      std::vector<default_t> defaults;
      for (const auto flow : {eRender, eCapture}) {
        for (const auto role : {eConsole, eMultimedia, eCommunications}) {
          defaults.push_back({flow, role, default_device(devices, flow, role)});
        }
      }
      BOOL needs_reboot = FALSE;  // asked for, or Windows would show a dialog and wait for it
      if (!install(nullptr, path.data(), 0, &needs_reboot)) {
        BOOST_LOG(warning) << "Couldn't install Steam's microphone driver: "sv << GetLastError();
        return false;
      }
      BOOST_LOG(info) << "Installed Steam's microphone driver"sv << (needs_reboot ? "; Windows needs a restart to use it"sv : ""sv);
      // Fixed, as for Steam's speakers: Windows adds an output and an input, and may make either the default after listing it.
      std::this_thread::sleep_for(5s);
      com_t<IPolicyConfig> policy;
      if (SUCCEEDED(CoCreateInstance(CLSID_CPolicyConfigClient, nullptr, CLSCTX_ALL, IID_IPolicyConfig, reinterpret_cast<void **>(&policy)))) {
        for (const auto &[flow, role, id] : defaults) {
          // Undo only what the driver did: the stream may have ended meanwhile and restored the host's own output.
          const auto current = utf_utils::to_utf8(default_device(devices, flow, role));
          const auto is_new = std::ranges::any_of(list_devices(devices, flow), [&current](const endpoint_t &endpoint) {
            return endpoint.id == current && endpoint.adapter.find(WANTED[0]) != std::string::npos;
          });
          if (is_new && !id.empty()) {
            policy->SetDefaultEndpoint(id.c_str(), role);
          }
        }
      }
      return true;
#else
      return false;
#endif
    }

    class wasapi_device_t: public device_t {
    public:
      ~wasapi_device_t() override {
        if (client) {
          client->Stop();
        }
      }

      /**
       * @brief Find the virtual microphone and start playing into it.
       *
       * @return Nothing on success, or a sentence for the user.
       */
      std::string open() {
        com_t<IMMDeviceEnumerator> devices;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices)))) {
          return "The host's sound system doesn't answer. Restart the host and try again.";
        }
        auto outputs = list_devices(devices.get(), eRender);
        const std::array taken {config::audio.sink, config::audio.virtual_sink, utf_utils::to_utf8(default_device(devices.get(), eRender, eConsole))};
        auto found = choose(outputs, WANTED, taken);
        if (!found && config::audio.install_steam_drivers && !config::audio.external_audio && !choose(outputs, std::span {WANTED}.first(1), {}) && install_steam_driver(devices.get())) {
          outputs = list_devices(devices.get(), eRender);
          found = choose(outputs, WANTED, taken);
        }
        if (!found) {
          return choose(outputs, WANTED, {}) ? "The host's virtual microphone already carries the host's own sound, so you would hear yourself. On the host, choose another sound output." : "The host has no virtual microphone. On the host, install Steam, or VB-CABLE (free, vb-audio.com/Cable) and restart it, then try again.";
        }
        for (const auto &input : list_devices(devices.get(), eCapture)) {
          if (input.adapter == found->adapter) {
            microphone = input.name;
          }
        }
        if (!start(devices.get(), utf_utils::from_utf8(found->id))) {
          return "The host couldn't open its virtual microphone. Restart the host and try again.";
        }
        return {};
      }

      bool play(std::span<const float> samples) override {
        const auto count = static_cast<UINT32>(samples.size());
        BYTE *data = nullptr;
        if (FAILED(renderer->GetBuffer(count, &data))) {
          return false;
        }
        std::ranges::copy(samples, reinterpret_cast<float *>(data));
        if (FAILED(renderer->ReleaseBuffer(count, 0))) {
          return false;
        }
        while (true) {
          UINT32 left = 0;
          if (FAILED(client->GetCurrentPadding(&left))) {
            return false;
          }
          if (left <= FRAME_SAMPLES) {
            return true;
          }
          if (WaitForSingleObject(event.get(), 1000) != WAIT_OBJECT_0) {
            return false;
          }
        }
      }

    private:
      bool start(IMMDeviceEnumerator *devices, const std::wstring &id) {
        WAVEFORMATEX format {};
        format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        format.nChannels = 1;
        format.nSamplesPerSec = SAMPLE_RATE;
        format.wBitsPerSample = 32;
        format.nBlockAlign = sizeof(float);
        format.nAvgBytesPerSec = SAMPLE_RATE * sizeof(float);
        constexpr REFERENCE_TIME buffer = 2'000'000;  // 200 ms: the longest packet on top of what is still playing

        com_t<IMMDevice> device;
        HRESULT status = devices->GetDevice(id.c_str(), &device);
        if (SUCCEEDED(status)) {
          status = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client));
        }
        if (SUCCEEDED(status)) {
          status = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, buffer, 0, &format, nullptr);
        }
        if (SUCCEEDED(status)) {
          status = client->SetEventHandle(event.get());
        }
        if (SUCCEEDED(status)) {
          status = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&renderer));
        }
        if (SUCCEEDED(status)) {
          status = client->Start();
        }
        if (FAILED(status)) {
          BOOST_LOG(warning) << "Couldn't play into the virtual microphone: 0x"sv << util::hex(status).to_string_view();
        }
        return SUCCEEDED(status);
      }

      com_scope_t com;  // first: everything below needs it
      std::unique_ptr<void, decltype(&CloseHandle)> event {CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle};
      com_t<IAudioClient> client;
      com_t<IAudioRenderClient> renderer;
    };
  }  // namespace

  opened_t open_device() {
    auto device = std::make_unique<wasapi_device_t>();
    if (auto error = device->open(); !error.empty()) {
      return std::unexpected {std::move(error)};
    }
    BOOST_LOG(info) << "Playing the client's microphone into ["sv << device->microphone << ']';
    return device;
  }
}  // namespace remote_ultra::microphone
