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
  #include <cstdint>
  #include <cstring>
  #include <mutex>
  #include <thread>
  #include <utility>

  // lib includes
  #include <wayland-client.h>

  // local includes
  #include "src/platform/linux/display_geometry.h"
  #include "src/platform/linux/wayland.h"

namespace remote_ultra::desktop_layout {
  namespace {
    std::mutex mutex;
    auto &current = *new layout_t;  ///< Guarded by `mutex`. Never destroyed: the thread may outlive main().

    void publish(layout_t layout) {
      const std::scoped_lock lock {mutex};
      current = std::move(layout);
    }

    layout_t read() {
      layout_t layout;
      platf::desktop_geometry_t desktop;
      for (const auto &monitor : wl::monitors()) {
        desktop.add(monitor->viewport);
        layout.monitors.emplace(monitor->name, monitor->viewport);
      }
      layout.desktop = desktop.bounds();
      return layout;
    }

    /**
     * @brief Notices that an output was added, changed or removed. Only the thread in watch() uses it.
     */
    struct watcher_t {
      struct output_t {
        wl_output *output;
        zxdg_output_v1 *xdg_output;
      };

      // Some compositors only report a new place or scale to a client that holds the xdg-output too.
      void add_xdg_output(output_t &output) const {
        if (manager && !output.xdg_output) {
          output.xdg_output = zxdg_output_manager_v1_get_xdg_output(manager, output.output);
        }
      }

      zxdg_output_manager_v1 *manager = nullptr;
      std::map<std::uint32_t, output_t> outputs;  ///< Outputs by registry name.
      bool changed = false;
    };

    const wl_output_listener output_listener {
      .geometry = [](void *, wl_output *, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, const char *, const char *, std::int32_t) {
      },
      .mode = [](void *, wl_output *, std::uint32_t, std::int32_t, std::int32_t, std::int32_t) {
      },
      // Follows every change of an output, its place in the desktop included.
      .done = [](void *data, wl_output *) {
        static_cast<watcher_t *>(data)->changed = true;
      },
      .scale = [](void *, wl_output *, std::int32_t) {
      },
    };

    const wl_registry_listener registry_listener {
      .global = [](void *data, wl_registry *registry, const std::uint32_t name, const char *interface, const std::uint32_t version) {
        auto *const self = static_cast<watcher_t *>(data);
        if (!std::strcmp(interface, wl_output_interface.name)) {
          auto *const output = static_cast<wl_output *>(wl_registry_bind(registry, name, &wl_output_interface, std::min(version, 2U)));
          wl_output_add_listener(output, &output_listener, data);
          self->add_xdg_output(self->outputs.emplace(name, watcher_t::output_t {output, nullptr}).first->second);
        } else if (!std::strcmp(interface, zxdg_output_manager_v1_interface.name)) {
          self->manager = static_cast<zxdg_output_manager_v1 *>(wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, std::min(version, 3U)));
          for (auto &[_, output] : self->outputs) {
            self->add_xdg_output(output);
          }
        }
      },
      .global_remove = [](void *data, wl_registry *, const std::uint32_t name) {
        auto *const self = static_cast<watcher_t *>(data);
        if (const auto output = self->outputs.find(name); output != self->outputs.end()) {
          if (output->second.xdg_output) {
            zxdg_output_v1_destroy(output->second.xdg_output);
          }
          wl_output_destroy(output->second.output);
          self->outputs.erase(output);
          self->changed = true;
        }
      },
    };

    void watch() {
      auto *const display = wl_display_connect(nullptr);
      if (!display) {
        return;
      }
      watcher_t watcher;
      wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, &watcher);
      while (wl_display_dispatch(display) >= 0) {
        if (std::exchange(watcher.changed, false)) {
          publish(read());
        }
      }
      publish({});
      wl_display_disconnect(display);
      // shortcut: not reconnected, add it if a compositor turns out to restart under a running host
    }
  }  // namespace

  void start() {
    std::thread {watch}.detach();
  }

  void follow(input::touch_port_t &port) {
    const std::scoped_lock lock {mutex};
    apply(port, current);
  }
}  // namespace remote_ultra::desktop_layout

#else

namespace remote_ultra::desktop_layout {
  void start() {
  }

  void follow(input::touch_port_t &) {
  }
}  // namespace remote_ultra::desktop_layout
#endif
