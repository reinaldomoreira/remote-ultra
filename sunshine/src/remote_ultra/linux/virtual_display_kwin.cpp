/**
 * @file src/remote_ultra/linux/virtual_display_kwin.cpp
 * @brief Virtual monitors on KDE Plasma (Wayland).
 *
 * KWin keeps a virtual output for as long as the Wayland connection that asked for it, so a crash of this
 * process removes it. Without any output left, KWin turns the physical monitors on in the same step, long before
 * the next start could lock the host; crash_lock_t is there for that.
 * Capture finds the output by name, through its own connection.
 */
// this include
#include "virtual_display_kwin.h"

#ifdef SUNSHINE_BUILD_KWIN
  // standard includes
  #include <algorithm>
  #include <cerrno>
  #include <chrono>
  #include <cmath>
  #include <cstdlib>
  #include <cstring>
  #include <filesystem>
  #include <format>
  #include <fstream>
  #include <functional>
  #include <iterator>
  #include <map>
  #include <mutex>
  #include <utility>

  // lib includes
  #include <gio/gio.h>
  #include <nlohmann/json.hpp>
  #include <poll.h>
  #include <sys/socket.h>
  #include <unistd.h>
  #include <wayland-client.h>

  // generated protocol headers
  #include <kde-output-order-v1.h>
  #include <zkde-screencast-unstable-v1.h>

  // local includes
  #include "src/config.h"
  #include "src/logging.h"
  #include "src/platform/common.h"

using namespace std::literals;

namespace platf {
  std::vector<std::string> kwin_display_names();
}

namespace remote_ultra::virtual_display {
  namespace kwin {
    namespace {
      constexpr auto REQUESTED_PREFIX = "remote-ultra-"sv;
      constexpr auto KWIN_PREFIX = "Virtual-"sv;
    }  // namespace

    std::string requested_name(const std::uint64_t id) {
      return std::format("{}{:016x}", REQUESTED_PREFIX, id);
    }

    std::string output_name(const std::uint64_t id) {
      return std::format("{}{}", KWIN_PREFIX, requested_name(id));
    }

    bool is_ours(const std::string_view name) {
      return name.starts_with(KWIN_PREFIX) && name.substr(KWIN_PREFIX.size()).starts_with(REQUESTED_PREFIX);
    }

    namespace {
      std::mutex live_mutex;
      std::vector<std::string> live;
    }  // namespace

    void set_live(const std::string &name, const bool exists) {
      std::scoped_lock lock {live_mutex};
      std::erase(live, name);
      if (exists) {
        live.push_back(name);
      }
    }

    void add_live(std::vector<std::string> &names) {
      std::scoped_lock lock {live_mutex};
      for (const auto &name : live) {
        if (!std::ranges::contains(names, name)) {
          names.push_back(name);
        }
      }
    }

    std::string monitor_to_capture(const std::string &display_name, const std::function<std::vector<std::string>()> &list) {
      std::vector<std::string> ours;
      add_live(ours);
      if (ours.empty() || std::ranges::contains(ours, display_name)) {
        return ours.empty() ? "" : display_name;
      }
      const auto all = list();
      return std::ranges::all_of(all, is_ours) ? ours.front() : "";
    }

    std::vector<output_t> parse_outputs(const std::string &json) {
      std::vector<output_t> outputs;
      try {
        const auto config = nlohmann::json::parse(json);
        for (const auto &output : config.at("outputs")) {
          output_t parsed {.name = output.at("name"), .connected = output.at("connected"), .modes = {}};
          for (const auto &mode : output.at("modes")) {
            const auto &size = mode.at("size");
            parsed.modes.push_back({
              .id = mode.at("id"),
              .width = size.at("width"),
              .height = size.at("height"),
              .refresh_mhz = static_cast<int>(std::lround(mode.at("refreshRate").get<double>() * 1000)),
            });
          }
          outputs.push_back(std::move(parsed));
        }
      } catch (const nlohmann::json::exception &err) {
        BOOST_LOG(warning) << "Couldn't read the monitors from kscreen-doctor: "sv << err.what();
        return {};
      }
      return outputs;
    }

    bool same_refresh(const int refresh_mhz, const request_t &request) {
      constexpr std::int64_t clock_step_mhz = 250'000'000;
      return std::abs(refresh_mhz - request.refresh_mhz) <= clock_step_mhz / (std::int64_t {request.width} * request.height);
    }

    std::optional<mode_t> closest_mode(const std::vector<output_t> &outputs, const std::string_view name, const request_t &request) {
      const auto output = std::ranges::find(outputs, name, &output_t::name);
      if (output == outputs.end()) {
        return std::nullopt;
      }
      std::optional<mode_t> best;
      for (const auto &mode : output->modes) {
        if (mode.width == request.width && mode.height == request.height &&
            (!best || std::abs(mode.refresh_mhz - request.refresh_mhz) < std::abs(best->refresh_mhz - request.refresh_mhz))) {
          best = mode;
        }
      }
      return best;
    }

    std::string custom_mode_argument(const std::string_view name, const request_t &request) {
      return std::format("output.{}.addCustomMode.{}.{}.{}.full", name, request.width, request.height, request.refresh_mhz);
    }

    std::vector<std::string> enable_arguments(const std::vector<output_t> &outputs, const std::vector<std::string> &names, const bool enabled) {
      std::vector<std::string> arguments;
      for (const auto &output : outputs) {
        if (output.connected && std::ranges::contains(names, output.name)) {
          arguments.push_back(std::format("output.{}.{}", output.name, enabled ? "enable" : "disable"));
        }
      }
      return arguments;
    }
  }  // namespace kwin

  namespace {
    constexpr auto WAYLAND_TIMEOUT = 5s;

    /**
     * @brief Run kscreen-doctor.
     *
     * Callers check the result themselves: it exits with 0 even when KWin refuses the change, and
     * `proc_t::running()` can collect its exit status first, which leaves GLib with an undefined one.
     *
     * @param arguments Its arguments.
     * @return What it printed; empty when it couldn't run.
     */
    std::string kscreen_doctor(const std::vector<std::string> &arguments) {
      std::vector<const gchar *> argv {"timeout", "10", "kscreen-doctor"};
      for (const auto &argument : arguments) {
        argv.push_back(argument.c_str());
      }
      argv.push_back(nullptr);

      g_autofree gchar *output = nullptr;
      g_autofree gchar *errors = nullptr;
      g_autoptr(GError) err = nullptr;
      if (!g_spawn_sync(nullptr, const_cast<gchar **>(argv.data()), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, &output, &errors, nullptr, &err)) {
        BOOST_LOG(warning) << "kscreen-doctor failed: "sv << err->message;
        return {};
      }
      if (errors && *errors) {
        BOOST_LOG(debug) << "kscreen-doctor: "sv << errors;
      }
      return output ? output : "";
    }

    std::vector<kwin::output_t> query_outputs() {
      return kwin::parse_outputs(kscreen_doctor({"--json"}));
    }

    struct wl_output_deleter_t {
      void operator()(wl_output *output) const {
        wl_output_release(output);
      }
    };

    /**
     * @brief A connection to KWin that follows the active monitors.
     */
    class connection_t {
    public:
      struct output_t {
        std::unique_ptr<wl_output, wl_output_deleter_t> handle;
        std::string name;
        int width = 0;
        int height = 0;
        int refresh_mhz = 0;
        bool done = false;  // everything above has arrived
      };

      connection_t():
          display_ {wl_display_connect(nullptr)} {
        if (!display_) {
          return;
        }
        registry_ = wl_display_get_registry(display_);
        wl_registry_add_listener(registry_, &registry_listener, this);
        // The first one announces the outputs, the second one describes them.
        wl_display_roundtrip(display_);
        wl_display_roundtrip(display_);
      }

      connection_t(const connection_t &) = delete;
      connection_t &operator=(const connection_t &) = delete;

      ~connection_t() {
        outputs.clear();
        if (stream_) {
          zkde_screencast_stream_unstable_v1_close(stream_);
        }
        if (screencast_) {
          zkde_screencast_unstable_v1_destroy(screencast_);
        }
        if (registry_) {
          wl_registry_destroy(registry_);
        }
        if (display_) {
          // Returns once KWin has handled the removal, which the next lock or relight relies on.
          wl_display_roundtrip(display_);
          wl_display_disconnect(display_);
        }
      }

      bool is_kwin() const {
        return is_kwin_;
      }

      int fd() const {
        return wl_display_get_fd(display_);
      }

      bool can_create() const {
        return screencast_ != nullptr;
      }

      /**
       * @brief Handle events until a condition holds.
       *
       * @param condition Checked after every batch of events.
       * @return Whether it held in time.
       */
      bool wait(const std::function<bool()> &condition) {
        const auto deadline = std::chrono::steady_clock::now() + WAYLAND_TIMEOUT;
        if (!display_ || wl_display_dispatch_pending(display_) < 0) {
          return false;
        }
        while (!condition()) {
          const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
          if (remaining <= 0ms || (wl_display_flush(display_) < 0 && errno != EAGAIN)) {
            return false;
          }
          pollfd pfd {.fd = wl_display_get_fd(display_), .events = POLLIN, .revents = 0};
          if (poll(&pfd, 1, static_cast<int>(remaining.count())) > 0 && wl_display_dispatch(display_) < 0) {
            return false;
          }
        }
        return true;
      }

      /**
       * @brief Create a monitor that lives as long as this connection.
       *
       * @param request The monitor.
       * @return Why it failed, or nothing.
       */
      std::optional<std::string> create(const request_t &request) {
        stream_ = zkde_screencast_unstable_v1_stream_virtual_output(
          screencast_,
          kwin::requested_name(request.id).c_str(),
          request.width,
          request.height,
          wl_fixed_from_int(1),
          ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED
        );
        zkde_screencast_stream_unstable_v1_add_listener(stream_, &stream_listener, this);

        const bool answered = wait([this, name = kwin::output_name(request.id)]() {
          return !stream_error_.empty() || (stream_ready_ && find(name));
        });
        if (!stream_error_.empty()) {
          return "KWin refused it: " + stream_error_;
        }
        if (!answered) {
          return "KWin didn't answer.";
        }
        return std::nullopt;
      }

      const output_t *find(const std::string_view name) const {
        const auto found = std::ranges::find_if(outputs, [name](const auto &entry) {
          return entry.second.done && entry.second.name == name;
        });
        return found == outputs.end() ? nullptr : &found->second;
      }

      /**
       * @brief List the active monitors that are not ours.
       *
       * @return Their names.
       */
      std::vector<std::string> physical() const {
        std::vector<std::string> names;
        for (const auto &[_, output] : outputs) {
          if (!kwin::is_ours(output.name)) {
            names.push_back(output.name);
          }
        }
        return names;
      }

      std::map<std::uint32_t, output_t> outputs;  ///< Active monitors by registry name.

    private:
      static void on_global(void *data, wl_registry *registry, const std::uint32_t name, const char *interface, const std::uint32_t version) {
        auto *self = static_cast<connection_t *>(data);
        if (!std::strcmp(interface, kde_output_order_v1_interface.name)) {
          self->is_kwin_ = true;
        } else if (!std::strcmp(interface, zkde_screencast_unstable_v1_interface.name)) {
          if (version >= ZKDE_SCREENCAST_UNSTABLE_V1_STREAM_VIRTUAL_OUTPUT_SINCE_VERSION) {
            self->screencast_ = static_cast<zkde_screencast_unstable_v1 *>(
              wl_registry_bind(registry, name, &zkde_screencast_unstable_v1_interface, ZKDE_SCREENCAST_UNSTABLE_V1_STREAM_VIRTUAL_OUTPUT_SINCE_VERSION)
            );
          }
        } else if (!std::strcmp(interface, wl_output_interface.name) && version >= WL_OUTPUT_NAME_SINCE_VERSION) {
          auto &output = self->outputs[name];
          output.handle.reset(static_cast<wl_output *>(wl_registry_bind(registry, name, &wl_output_interface, WL_OUTPUT_NAME_SINCE_VERSION)));
          wl_output_add_listener(output.handle.get(), &output_listener, &output);
        }
      }

      static void on_global_remove(void *data, wl_registry *, const std::uint32_t name) {
        static_cast<connection_t *>(data)->outputs.erase(name);
      }

      static const wl_registry_listener registry_listener;
      static const wl_output_listener output_listener;
      static const zkde_screencast_stream_unstable_v1_listener stream_listener;

      wl_display *display_ = nullptr;
      wl_registry *registry_ = nullptr;
      zkde_screencast_unstable_v1 *screencast_ = nullptr;
      zkde_screencast_stream_unstable_v1 *stream_ = nullptr;
      bool is_kwin_ = false;
      bool stream_ready_ = false;
      std::string stream_error_;
    };

    const wl_registry_listener connection_t::registry_listener {
      .global = on_global,
      .global_remove = on_global_remove,
    };

    const wl_output_listener connection_t::output_listener {
      .geometry = [](void *, wl_output *, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, const char *, const char *, std::int32_t) {
      },
      .mode = [](void *data, wl_output *, const std::uint32_t flags, const std::int32_t width, const std::int32_t height, const std::int32_t refresh) {
        if (flags & WL_OUTPUT_MODE_CURRENT) {
          auto *output = static_cast<output_t *>(data);
          output->width = width;
          output->height = height;
          output->refresh_mhz = refresh;
        }
      },
      .done = [](void *data, wl_output *) {
        static_cast<output_t *>(data)->done = true;
      },
      .scale = [](void *, wl_output *, std::int32_t) {
      },
      .name = [](void *data, wl_output *, const char *name) {
        static_cast<output_t *>(data)->name = name;
      },
      .description = [](void *, wl_output *, const char *) {
      },
    };

    const zkde_screencast_stream_unstable_v1_listener connection_t::stream_listener {
      .closed = [](void *data, zkde_screencast_stream_unstable_v1 *) {
        static_cast<connection_t *>(data)->stream_error_ = "the stream was closed";
      },
      .created = [](void *data, zkde_screencast_stream_unstable_v1 *, std::uint32_t) {
        static_cast<connection_t *>(data)->stream_ready_ = true;
      },
      .failed = [](void *data, zkde_screencast_stream_unstable_v1 *, const char *message) {
        static_cast<connection_t *>(data)->stream_error_ = message && *message ? message : "unknown error";
      },
      .serial = [](void *, zkde_screencast_stream_unstable_v1 *, std::uint32_t, std::uint32_t) {
      },
    };

    /**
     * @brief Locks the host if this process dies, before KWin turns the physical monitors on.
     *
     * A helper process shares the connection's socket, so KWin keeps the virtual monitor until the helper has
     * locked the host and exits too. It ignores the signals that a service manager sends to what a crash leaves.
     */
    class crash_lock_t {
    public:
      explicit crash_lock_t(const int wayland_fd) {
        // Unlike a pipe, a socket can be written to without SIGPIPE when the helper is gone.
        int ends[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0) {
          BOOST_LOG(warning) << "A crash would leave the host unlocked: "sv << std::strerror(errno);
          return;
        }
        fd_ = ends[0];

        // Reads a line when the monitor is removed as usual, and the end of the file after a crash.
        constexpr auto script = R"(trap '' HUP INT TERM
read -r _ && exit
call() { dbus-send --session --print-reply --reply-timeout=10000 --dest=org.freedesktop.ScreenSaver /org/freedesktop/ScreenSaver org.freedesktop.ScreenSaver."$1"; }
for _ in 1 2; do
  call GetActive | grep -q 'boolean true' && exit
  call Lock
done)";
        const gchar *argv[] {"sh", "-c", script, nullptr};
        const int target_fd = 3;
        constexpr auto flags = static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
        g_autofree gchar *dbus_send = g_find_program_in_path("dbus-send");
        g_autoptr(GError) err = nullptr;
        if (!dbus_send) {
          BOOST_LOG(warning) << "A crash would leave the host unlocked: dbus-send is not installed"sv;
        } else if (!g_spawn_async_with_pipes_and_fds(nullptr, argv, nullptr, flags, nullptr, nullptr, ends[1], -1, -1, &wayland_fd, &target_fd, 1, nullptr, nullptr, nullptr, nullptr, &err)) {
          BOOST_LOG(warning) << "A crash would leave the host unlocked: "sv << err->message;
        }
        close(ends[1]);
      }

      crash_lock_t(const crash_lock_t &) = delete;
      crash_lock_t &operator=(const crash_lock_t &) = delete;

      ~crash_lock_t() {
        if (fd_ >= 0) {
          send(fd_, "\n", 1, MSG_NOSIGNAL);
          close(fd_);
        }
      }

    private:
      int fd_ = -1;
    };

    /**
     * @brief What the backend and its monitors share, with a copy on disk for the next start after a crash.
     */
    class state_t {
    public:
      state_t():
          // Emptied at logout and reboot, when nothing is left to recover either.
          file_ {std::filesystem::path {g_get_user_runtime_dir()} / "remote-ultra-virtual-display"} {
      }

      void add_monitor() {
        ++monitors_;
        save();
      }

      void remove_monitor() {
        --monitors_;
        if (monitors_ > 0) {
          stay_dark();
        }
        save();
      }

      /**
       * @brief Turn the physical monitors off again if they should be.
       *
       * KWin remembers a layout per set of connected monitors, so adding or removing one can light them.
       */
      void stay_dark() {
        if (!dark_.empty() && !darken()) {
          BOOST_LOG(error) << "Physical monitors may be on: couldn't turn them off again"sv;
        }
      }

      bool darken() {
        connection_t connection;
        const auto names = connection.physical();
        if (names.empty()) {
          return connection.is_kwin();
        }
        for (const auto &name : names) {
          if (!std::ranges::contains(dark_, name)) {
            dark_.push_back(name);
          }
        }
        save();
        kscreen_doctor(kwin::enable_arguments(query_outputs(), names, false));
        return connection.wait([&connection]() {
          return connection.physical().empty();
        });
      }

      bool relight() {
        if (!light(dark_)) {
          return false;
        }
        dark_.clear();
        save();
        return true;
      }

      /**
       * @brief Turn monitors on.
       *
       * @param names Their names; unplugged ones are skipped.
       * @return Whether all of them are on.
       */
      static bool light(const std::vector<std::string> &names) {
        if (names.empty()) {
          return true;
        }
        const auto outputs = query_outputs();
        const auto arguments = kwin::enable_arguments(outputs, names, true);
        if (arguments.empty()) {
          return !outputs.empty();
        }
        kscreen_doctor(arguments);
        connection_t connection;
        return connection.wait([&]() {
          return std::ranges::all_of(outputs, [&](const auto &output) {
            return !output.connected || !std::ranges::contains(names, output.name) || connection.find(output.name);
          });
        });
      }

      bool recover(const std::function<void()> &before_relight) {
        std::ifstream file {file_};
        if (!file) {
          return false;
        }
        for (std::string name; std::getline(file, name);) {
          dark_.push_back(name);
        }
        before_relight();
        if (!relight()) {
          BOOST_LOG(error) << "Couldn't turn the physical monitors back on"sv;
        }
        return true;
      }

    private:
      void save() const {
        if (monitors_ == 0 && dark_.empty()) {
          std::error_code ec;
          std::filesystem::remove(file_, ec);
          return;
        }
        std::ofstream file {file_};
        for (const auto &name : dark_) {
          file << name << '\n';
        }
        if (!file.flush()) {
          BOOST_LOG(warning) << "Couldn't write "sv << file_ << "; a crash would go unnoticed"sv;
        }
      }

      std::filesystem::path file_;
      int monitors_ = 0;
      std::vector<std::string> dark_;  // physical monitors we turned off
    };

    class kwin_monitor_t: public monitor_t {
    public:
      kwin_monitor_t(std::unique_ptr<connection_t> connection, std::string name, std::shared_ptr<state_t> state):
          connection_ {std::move(connection)},
          name_ {std::move(name)},
          state_ {std::move(state)} {
        if (config::virtual_display.lock_on_disconnect) {
          crash_lock_.emplace(connection_->fd());
        }
        state_->add_monitor();
        kwin::set_live(name_, true);
      }

      ~kwin_monitor_t() override {
        kwin::set_live(name_, false);
        connection_.reset();
        state_->remove_monitor();
      }

      std::string selector() const override {
        return name_;
      }

      void make_primary() override {
        kscreen_doctor({std::format("output.{}.primary", name_)});
      }

    private:
      std::optional<crash_lock_t> crash_lock_;
      std::unique_ptr<connection_t> connection_;
      std::string name_;
      std::shared_ptr<state_t> state_;
    };

    /**
     * @brief Give a monitor the requested mode, and make it primary if requested.
     *
     * A virtual output starts at 60 Hz, or in the mode KWin remembers for its name.
     */
    void configure(connection_t &connection, const std::string &name, const request_t &request) {
      const auto has_mode = [&connection, &name](const request_t &wanted) {
        const auto *output = connection.find(name);
        return output && output->width == wanted.width && output->height == wanted.height && kwin::same_refresh(output->refresh_mhz, wanted);
      };

      std::vector<std::string> arguments;
      std::optional<kwin::mode_t> mode;
      if (!has_mode(request)) {
        mode = kwin::closest_mode(query_outputs(), name, request);
        if (!mode || !kwin::same_refresh(mode->refresh_mhz, request)) {
          kscreen_doctor({kwin::custom_mode_argument(name, request)});
          mode = kwin::closest_mode(query_outputs(), name, request);
        }
        if (mode) {
          arguments.push_back(std::format("output.{}.mode.{}", name, mode->id));
        }
      }
      if (request.primary) {
        arguments.push_back(std::format("output.{}.primary", name));
      }
      if (!arguments.empty()) {
        kscreen_doctor(arguments);
      }
      if (mode) {
        auto chosen = request;
        chosen.refresh_mhz = mode->refresh_mhz;
        connection.wait([&]() {
          return has_mode(chosen);
        });
      }
      if (!has_mode(request)) {
        const auto *output = connection.find(name);
        BOOST_LOG(warning) << "Virtual monitor ["sv << name << "] runs at "sv << (output ? output->width : 0) << 'x' << (output ? output->height : 0) << '@' << (output ? output->refresh_mhz : 0) / 1000.0
                           << " instead of "sv << request.width << 'x' << request.height << '@' << request.refresh_mhz / 1000.0
                           << "; refresh rates other than 60 Hz need Plasma 6.7 and kscreen-doctor"sv;
      }
    }

    class kwin_backend_t: public backend_t {
    public:
      std::expected<std::unique_ptr<monitor_t>, std::string> create(const request_t &request) override {
        auto connection = std::make_unique<connection_t>();
        if (!connection->can_create()) {
          return std::unexpected {"KWin doesn't let this program create monitors."s};
        }
        const auto physical = connection->physical();
        if (auto err = connection->create(request)) {
          return std::unexpected {std::move(*err)};
        }
        state_->stay_dark();

        // KWin remembers a layout per set of connected monitors: after a session in privacy mode, the same
        // virtual monitor would turn the physical ones off again.
        std::vector<std::string> lost;
        std::ranges::copy_if(physical, std::back_inserter(lost), [&connection](const std::string &output) {
          return !connection->find(output);
        });
        if (!state_t::light(lost)) {
          BOOST_LOG(warning) << "Creating the virtual monitor turned physical monitors off"sv;
        }

        const auto name = kwin::output_name(request.id);
        configure(*connection, name, request);
        if (request.hdr) {
          BOOST_LOG(info) << "KWin has no HDR on virtual monitors; ["sv << name << "] is SDR"sv;
        }
        // Nobody reads this connection from now on, so stop the events that would pile up in it.
        connection->outputs.clear();
        return std::make_unique<kwin_monitor_t>(std::move(connection), name, state_);
      }

      bool has_physical_display() override {
        return !connection_t {}.physical().empty();
      }

      bool set_physical_dark(const bool dark) override {
        return dark ? state_->darken() : state_->relight();
      }

      bool lock_host() override {
        g_autoptr(GError) err = nullptr;
        g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
        if (bus) {
          g_dbus_connection_set_exit_on_close(bus, FALSE);
        }
        const auto call = [&bus, &err](const char *method, const GVariantType *reply) {
          return g_dbus_connection_call_sync(bus, "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver", method, nullptr, reply, G_DBUS_CALL_FLAGS_NONE, 10000, nullptr, &err);
        };
        const auto is_locked = [&call]() -> std::optional<bool> {
          g_autoptr(GVariant) active = call("GetActive", G_VARIANT_TYPE("(b)"));
          if (!active) {
            return std::nullopt;
          }
          gboolean locked = FALSE;
          g_variant_get(active, "(b)", &locked);
          return locked;
        };
        // Never lock twice: if its lock screen has crashed, KWin answers the second one with a SIGUSR1 to its own process group.
        auto locked = bus ? is_locked() : std::nullopt;
        if (locked == false) {
          // The answer to Lock comes once the screen is locked, but also when a policy forbids locking.
          g_autoptr(GVariant) answer = call("Lock", nullptr);
          locked = answer ? is_locked() : std::nullopt;
        }
        if (!locked) {
          BOOST_LOG(error) << "Couldn't lock the screen: "sv << err->message;
        }
        return locked.value_or(false);
      }

      bool recover(const std::function<void()> &before_relight) override {
        return state_->recover(before_relight);
      }

    private:
      std::shared_ptr<state_t> state_ = std::make_shared<state_t>();
    };
  }  // namespace

  std::string kwin::capture_blocker() {
    const auto &capture = config::video.capture;
    if (capture.empty() || capture == "kwin" || !std::getenv("WAYLAND_DISPLAY") || !connection_t {}.is_kwin()) {
      return {};
    }
    return std::format("Its capture method is set to {}, which can't capture them: set it to Autodetect or KWin Screencast in the host's settings, under Advanced.", capture);
  }

  std::unique_ptr<backend_t> make_backend() {
    if (!std::getenv("WAYLAND_DISPLAY")) {
      return nullptr;
    }
    if (const auto &capture = config::video.capture; !capture.empty() && capture != "kwin") {
      static std::once_flag logged;
      std::call_once(logged, []() {
        if (const auto blocker = kwin::capture_blocker(); !blocker.empty()) {
          BOOST_LOG(warning) << "This host can't create virtual monitors. "sv << blocker;
        }
      });
      return nullptr;
    }
    bool available;
    {
      const connection_t connection;
      if (!connection.is_kwin()) {
        return nullptr;
      }
      available = connection.can_create();
    }
    if (!available) {
      // Asks KWin for the permission, which only new connections get.
      platf::kwin_display_names();
      available = connection_t {}.can_create();
    }
    return available ? std::make_unique<kwin_backend_t>() : nullptr;
  }
}  // namespace remote_ultra::virtual_display
#else
namespace remote_ultra::virtual_display {
  std::unique_ptr<backend_t> make_backend() {
    return nullptr;
  }
}  // namespace remote_ultra::virtual_display
#endif
