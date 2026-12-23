/**
 * @file src/remote_ultra/linux/microphone_linux.cpp
 * @brief Virtual microphone on Linux: a silent PulseAudio output whose sound apps record as a microphone.
 */
// standard includes
#include <ranges>
#include <string_view>

// lib includes
#include <pulse/error.h>
#include <pulse/pulseaudio.h>
#include <pulse/simple.h>

// local includes
#include "src/logging.h"
#include "src/remote_ultra/microphone.h"

using namespace std::literals;

namespace remote_ultra::microphone {
  namespace {
    /**
     * @brief Connection to the sound server that adds modules and removes them again.
     */
    class modules_t {
    public:
      modules_t():
          loop {pa_mainloop_new(), pa_mainloop_free},
          context {pa_context_new(pa_mainloop_get_api(loop.get()), "remote-ultra"), pa_context_unref} {
        if (pa_context_connect(context.get(), nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0) {
          return;
        }
        while (PA_CONTEXT_IS_GOOD(pa_context_get_state(context.get())) && !is_ready()) {
          if (pa_mainloop_iterate(loop.get(), 1, nullptr) < 0) {
            return;
          }
        }
      }

      ~modules_t() {
        unload(loaded);
        pa_context_disconnect(context.get());
      }

      modules_t(const modules_t &) = delete;
      modules_t &operator=(const modules_t &) = delete;

      /**
       * @brief Unload the modules of a host that was killed: the sound server keeps them, and apps would see two microphones.
       *
       * @param text Text that only the arguments of our modules contain.
       */
      void unload_leftovers(const char *text) {
        if (!is_ready()) {
          return;
        }
        std::pair<std::string_view, std::vector<std::uint32_t>> search {text, {}};
        const auto collect = [](pa_context *, const pa_module_info *module, int, void *userdata) {
          auto &[wanted, found] = *static_cast<decltype(search) *>(userdata);
          if (module && module->argument && std::string_view {module->argument}.contains(wanted)) {
            found.push_back(module->index);
          }
        };
        finish(pa_context_get_module_info_list(context.get(), collect, &search));
        unload(search.second);
      }

      /**
       * @brief Load a module for as long as this object lives.
       *
       * @param name Name of the module.
       * @param arguments Its arguments.
       * @return Whether it was loaded.
       */
      bool load(const char *name, const char *arguments) {
        std::uint32_t index = PA_INVALID_INDEX;
        if (is_ready()) {
          const auto store = [](pa_context *, std::uint32_t result, void *userdata) {
            *static_cast<std::uint32_t *>(userdata) = result;
          };
          finish(pa_context_load_module(context.get(), name, arguments, store, &index));
        }
        if (index == PA_INVALID_INDEX) {
          BOOST_LOG(warning) << "Couldn't load "sv << name << ": "sv << pa_strerror(pa_context_errno(context.get()));
          return false;
        }
        loaded.push_back(index);
        return true;
      }

    private:
      bool is_ready() const {
        return pa_context_get_state(context.get()) == PA_CONTEXT_READY;
      }

      void unload(const std::vector<std::uint32_t> &indexes) {
        for (const auto index : indexes | std::views::reverse) {
          finish(pa_context_unload_module(context.get(), index, nullptr, nullptr));
        }
      }

      void finish(pa_operation *operation) {
        if (!operation) {
          return;
        }
        while (pa_operation_get_state(operation) == PA_OPERATION_RUNNING && pa_mainloop_iterate(loop.get(), 1, nullptr) >= 0) {
        }
        pa_operation_unref(operation);
      }

      std::unique_ptr<pa_mainloop, decltype(&pa_mainloop_free)> loop;
      std::unique_ptr<pa_context, decltype(&pa_context_unref)> context;
      std::vector<std::uint32_t> loaded;
    };

    class pulse_device_t: public device_t {
    public:
      /**
       * @brief Create the microphone and connect to it.
       *
       * @return Whether it worked.
       */
      bool open() {
        // shortcut: also takes the microphone of a second host of the same user; name it after the port if anyone runs two.
        modules.unload_leftovers("remote-ultra-microphone-input");
        if (!modules.load("module-null-sink", "sink_name=remote-ultra-microphone-input rate=48000 channels=1 channel_map=mono sink_properties=device.description=Remote-Ultra-Microphone-Input") ||
            !modules.load("module-remap-source", "master=remote-ultra-microphone-input.monitor source_name=remote-ultra-microphone source_properties=device.description=Remote-Ultra-Microphone")) {
          return false;
        }
        const pa_sample_spec format {PA_SAMPLE_FLOAT32NE, SAMPLE_RATE, 1};
        constexpr auto automatic = static_cast<std::uint32_t>(-1);
        // Writes return once two frames are left to play, and an empty buffer plays silence instead of refilling first.
        const pa_buffer_attr buffer {automatic, 2 * FRAME_SAMPLES * sizeof(float), 0, automatic, automatic};
        int error = 0;
        stream.reset(pa_simple_new(nullptr, "remote-ultra", PA_STREAM_PLAYBACK, "remote-ultra-microphone-input", "Client microphone", &format, nullptr, &buffer, &error));
        if (!stream) {
          BOOST_LOG(warning) << "Couldn't play into the virtual microphone: "sv << pa_strerror(error);
          return false;
        }
        microphone = "Remote-Ultra-Microphone";
        return true;
      }

      // shortcut: blocks for as long as someone suspends the output by hand. Until then the next client's POST gets no
      // answer, and a shutdown waits for this thread until the forced abort. Use the asynchronous API if that ever happens.
      bool play(std::span<const float> samples) override {
        return pa_simple_write(stream.get(), samples.data(), samples.size_bytes(), nullptr) >= 0;
      }

    private:
      modules_t modules;
      std::unique_ptr<pa_simple, decltype(&pa_simple_free)> stream {nullptr, pa_simple_free};  // last: closed before its output goes away
    };
  }  // namespace

  opened_t open_device() {
    auto device = std::make_unique<pulse_device_t>();
    if (!device->open()) {
      return std::unexpected {"The host couldn't create a virtual microphone. On the host, check that PulseAudio is running, or PipeWire with the pipewire-pulse package."s};
    }
    return device;
  }
}  // namespace remote_ultra::microphone
