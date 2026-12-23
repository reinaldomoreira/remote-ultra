/**
 * @file src/remote_ultra/linux/desktop_layout.cpp
 * @brief Keeps absolute input on target when the monitors of a Wayland session change during a stream.
 */
// this include
#include "desktop_layout.h"

namespace remote_ultra::desktop_layout {
  void apply(input::touch_port_t &port, const layout_t &layout) {
    const auto &desktop = layout.desktop;
    if (desktop.width <= 0 || desktop.height <= 0 || port.env_logical_width <= 0 || port.env_logical_height <= 0) {
      return;
    }
    port.env_offset_x = desktop.offset_x;
    port.env_offset_y = desktop.offset_y;
    port.env_width = desktop.width;
    port.env_height = desktop.height;
    port.env_logical_width = desktop.logical_width;
    port.env_logical_height = desktop.logical_height;

    const auto monitor = layout.monitors.find(port.output_name);
    if (monitor == layout.monitors.end() || monitor->second.logical_width <= 0 || monitor->second.logical_height <= 0) {
      return;
    }
    const auto &now = monitor->second;
    if (port.logical_width > 0) {
      // Physical pixels per logical one: the picture keeps its size when only the scale changes.
      port.scalar_tpcoords *= static_cast<float>(port.logical_width) / static_cast<float>(now.logical_width);
    }
    port.offset_x = now.offset_x;
    port.offset_y = now.offset_y;
    port.logical_width = now.logical_width;
    port.logical_height = now.logical_height;
  }
}  // namespace remote_ultra::desktop_layout

#ifdef SUNSHINE_BUILD_WAYLAND
  // standard includes
  #include <algorithm>
  #include <atomic>
  #include <chrono>
  #include <cstdint>
  #include <cstring>
  #include <filesystem>
  #include <mutex>
  #include <thread>
  #include <utility>

  // lib includes
  #include <lizardbyte/common/env.h>
  #include <wayland-client.h>

  // generated protocol headers
  #include <xdg-output-unstable-v1.h>

  // local includes
  #include "src/platform/linux/display_geometry.h"

// The thread is not joined at exit, as a hung compositor would block it. So nothing in it may use what dies with
// main(): the loggers, and with them wl::monitors() and wl::monitor_t.
namespace remote_ultra::desktop_layout {
  namespace {
    std::mutex mutex;
    auto &current = *new layout_t;  ///< Guarded by `mutex`. Never destroyed.
    std::atomic_uint revisions;

    /**
     * @brief The outputs of the session. Only the thread in watch() uses it.
     */
    struct watcher_t {
      struct output_t {
        watcher_t *watcher;
        wl_output *output;
        zxdg_output_v1 *xdg_output = nullptr;
        std::string name;
        platf::touch_port_t viewport {};  ///< The same values as in wl::monitor_t.
        bool placed = false;  ///< Whether the compositor said where the output is.
      };

      void describe(output_t &output) const;
      static void release(const output_t &output);

      zxdg_output_manager_v1 *manager = nullptr;
      std::map<std::uint32_t, output_t> outputs;  ///< Outputs by registry name.
      bool changed = false;
    };

    const wl_output_listener output_listener {
      .geometry = [](void *data, wl_output *, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, const char *, const char *, const std::int32_t transform) {
        static_cast<watcher_t::output_t *>(data)->viewport.transform = transform;
      },
      .mode = [](void *data, wl_output *, const std::uint32_t flags, const std::int32_t width, const std::int32_t height, std::int32_t) {
        if (flags & WL_OUTPUT_MODE_CURRENT) {
          auto &viewport = static_cast<watcher_t::output_t *>(data)->viewport;
          viewport.width = width;
          viewport.height = height;
        }
      },
      // Follows every change of an output, its place in the desktop included.
      .done = [](void *data, wl_output *) {
        static_cast<watcher_t::output_t *>(data)->watcher->changed = true;
      },
      .scale = [](void *, wl_output *, std::int32_t) {
      },
    };

    const zxdg_output_v1_listener xdg_output_listener {
      .logical_position = [](void *data, zxdg_output_v1 *, const std::int32_t x, const std::int32_t y) {
        auto &viewport = static_cast<watcher_t::output_t *>(data)->viewport;
        viewport.offset_x = x;
        viewport.offset_y = y;
      },
      .logical_size = [](void *data, zxdg_output_v1 *, const std::int32_t width, const std::int32_t height) {
        auto &output = *static_cast<watcher_t::output_t *>(data);
        output.viewport.logical_width = width;
        output.viewport.logical_height = height;
        output.placed = true;
      },
      .done = [](void *data, zxdg_output_v1 *) {
        static_cast<watcher_t::output_t *>(data)->watcher->changed = true;
      },
      .name = [](void *data, zxdg_output_v1 *, const char *name) {
        static_cast<watcher_t::output_t *>(data)->name = name;
      },
      .description = [](void *, zxdg_output_v1 *, const char *) {
      },
    };

    void watcher_t::describe(output_t &output) const {
      if (manager && !output.xdg_output) {
        output.xdg_output = zxdg_output_manager_v1_get_xdg_output(manager, output.output);
        zxdg_output_v1_add_listener(output.xdg_output, &xdg_output_listener, &output);
      }
    }

    void watcher_t::release(const output_t &output) {
      if (output.xdg_output) {
        zxdg_output_v1_destroy(output.xdg_output);
      }
      wl_output_destroy(output.output);
    }

    const wl_registry_listener registry_listener {
      .global = [](void *data, wl_registry *registry, const std::uint32_t name, const char *interface, const std::uint32_t version) {
        auto *const self = static_cast<watcher_t *>(data);
        if (!std::strcmp(interface, wl_output_interface.name)) {
          auto *const handle = static_cast<wl_output *>(wl_registry_bind(registry, name, &wl_output_interface, std::min(version, 2U)));
          auto &output = self->outputs.emplace(name, watcher_t::output_t {.watcher = self, .output = handle}).first->second;
          wl_output_add_listener(handle, &output_listener, &output);
          self->describe(output);
        } else if (!std::strcmp(interface, zxdg_output_manager_v1_interface.name)) {
          self->manager = static_cast<zxdg_output_manager_v1 *>(wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, std::min(version, 3U)));
          for (auto &[_, output] : self->outputs) {
            self->describe(output);
          }
        }
      },
      .global_remove = [](void *data, wl_registry *, const std::uint32_t name) {
        auto *const self = static_cast<watcher_t *>(data);
        if (const auto output = self->outputs.find(name); output != self->outputs.end()) {
          watcher_t::release(output->second);
          self->outputs.erase(output);
          self->changed = true;
        }
      },
    };

    /**
     * @brief Publish the layout until the compositor ends.
     *
     * @param display Connection to the compositor; closed on return.
     */
    void watch(wl_display *display) {
      watcher_t watcher;
      auto *const registry = wl_display_get_registry(display);
      wl_registry_add_listener(registry, &registry_listener, &watcher);
      while (wl_display_dispatch(display) >= 0) {
        // A new output is announced before its place in the desktop: another `done` follows.
        const bool placed = std::ranges::all_of(watcher.outputs, [](const auto &entry) {
          return entry.second.placed;
        });
        if (!watcher.changed || !placed) {
          continue;
        }
        watcher.changed = false;
        layout_t layout;
        platf::desktop_geometry_t desktop;
        for (const auto &[_, output] : watcher.outputs) {
          desktop.add(output.viewport);
          layout.monitors.emplace(output.name, output.viewport);
        }
        layout.desktop = desktop.bounds();
        publish(std::move(layout));
      }
      publish({});
      for (const auto &[_, output] : watcher.outputs) {
        watcher_t::release(output);
      }
      if (watcher.manager) {
        zxdg_output_manager_v1_destroy(watcher.manager);
      }
      wl_registry_destroy(registry);
      wl_display_disconnect(display);
    }

    /**
     * @brief Watch the session's compositor, and the one that takes its place after a crash or a restart.
     *
     * @param display Connection to the running compositor.
     * @param socket Full path of its socket.
     */
    [[noreturn]] void watch_session(wl_display *display, const std::filesystem::path &socket) {
      while (true) {
        watch(display);
        do {
          std::this_thread::sleep_for(std::chrono::seconds {1});
        } while (!(display = wl_display_connect(socket.c_str())));
      }
    }
  }  // namespace

  void start() {
    // The environment is read here because later parts of the start-up change it
    if (auto *const display = wl_display_connect(nullptr)) {
      std::string name = "wayland-0";  // what libwayland takes without the variable
      static_cast<void>(lizardbyte::common::get_env("WAYLAND_DISPLAY", name));
      const std::filesystem::path runtime_dir {lizardbyte::common::get_env("XDG_RUNTIME_DIR")};
      std::thread {watch_session, display, runtime_dir / name}.detach();
    }
  }

  void follow(input::touch_port_t &port) {
    const std::scoped_lock lock {mutex};
    apply(port, current);
  }

  bool outdated(const platf::touch_port_t &monitor, const unsigned since) {
    if (monitor.logical_width <= 0) {
      if (const auto *old = getenv("REMOTE_ULTRA_NO_FIX"); old && *old) {
        return false;
      }
      return revision() != since;
    }
    const std::scoped_lock lock {mutex};
    const auto now = current.monitors.find(monitor.output_name);
    return now != current.monitors.end() && now->second.transform != monitor.transform;
  }

  void publish(layout_t layout) {
    const std::scoped_lock lock {mutex};
    current = std::move(layout);
    if (!current.monitors.empty()) {
      ++revisions;
    }
  }

  unsigned revision() {
    return revisions;
  }
}  // namespace remote_ultra::desktop_layout

#else

namespace remote_ultra::desktop_layout {
  void start() {
  }

  void follow(input::touch_port_t &) {
  }

  bool outdated(const platf::touch_port_t &, unsigned) {
    return false;
  }

  unsigned revision() {
    return 0;
  }
}  // namespace remote_ultra::desktop_layout
#endif
