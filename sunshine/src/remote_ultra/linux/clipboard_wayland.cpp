/**
 * @file src/remote_ultra/linux/clipboard_wayland.cpp
 * @brief Clipboard of a Wayland session, through a data-control protocol (KDE Plasma, wlroots).
 *
 * Wayland shows the clipboard only to the focused window, so Qt cannot watch it from the background.
 */
// this include
#include "clipboard_wayland.h"

#if defined SUNSHINE_BUILD_WAYLAND && defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // standard includes
  #include <algorithm>
  #include <array>
  #include <cerrno>
  #include <chrono>
  #include <csignal>
  #include <cstdint>
  #include <cstring>
  #include <memory>
  #include <mutex>
  #include <string_view>
  #include <thread>
  #include <utility>

  // lib includes
  #include <fcntl.h>
  #include <poll.h>
  #include <QBuffer>
  #include <QImage>
  #include <QMimeData>
  #include <sys/eventfd.h>
  #include <unistd.h>
  #include <wayland-client.h>

  // generated protocol headers
  #include <wlr-data-control-unstable-v1.h>

  // local includes
  #include "src/logging.h"

using namespace std::literals;

namespace remote_ultra::clipboard::wayland {
  namespace {
    constexpr auto COMPOSITOR_TIMEOUT = 1s;
    constexpr auto TRANSFER_TIMEOUT = 5s;  ///< For all of a read, and for each pause of a write.
    constexpr std::size_t MAX_FORMATS = 256;
    constexpr auto EXT_MANAGER = "ext_data_control_manager_v1";

    constexpr std::array TEXT_FORMATS {"text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "TEXT", "STRING"};

    using clock_t = std::chrono::steady_clock;

    /**
     * @brief Wait for a file descriptor.
     *
     * @param fd What to wait for.
     * @param events Events to wait for.
     * @param deadline When to give up.
     * @return False when nothing happened in time.
     */
    bool wait_for(const int fd, const short events, const clock_t::time_point deadline) {
      pollfd pfd {.fd = fd, .events = events, .revents = 0};
      while (true) {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - clock_t::now());
        if (remaining <= 0ms) {
          return false;
        }
        if (const auto ready = poll(&pfd, 1, static_cast<int>(remaining.count())); ready > 0) {
          return true;
        } else if (ready < 0 && errno != EINTR) {
          return false;
        }
      }
    }

    /**
     * @brief The connection to the compositor. After connect(), only the thread in run() uses it.
     */
    class connection_t {
    public:
      connection_t() = default;
      connection_t(const connection_t &) = delete;
      connection_t &operator=(const connection_t &) = delete;

      ~connection_t() {
        source_.reset();
        offer_.reset();
        announced_.reset();
        if (display_) {
          wl_display_disconnect(display_);
        }
        if (wake_ >= 0) {
          close(wake_);
        }
      }

      /**
       * @brief Connect and find the clipboard.
       *
       * @return Whether it can be watched, and if not, why.
       */
      session_e connect() {
        display_ = wl_display_connect(nullptr);
        if (!display_) {
          return session_e::none;
        }
        wake_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        wl_registry_add_listener(wl_display_get_registry(display_), &registry_listener, this);
        if (wake_ < 0 || !roundtrip()) {
          return session_e::unresponsive;
        }
        if (!manager_ || !seat_) {
          return session_e::unsupported;
        }
        device_ = zwlr_data_control_manager_v1_get_data_device(manager_, seat_);
        zwlr_data_control_device_v1_add_listener(device_, &device_listener, this);
        // The compositor starts with what is already in the clipboard, which is not a change.
        if (!roundtrip() || finished_) {
          return session_e::unresponsive;
        }
        changed_ = false;
        return session_e::shared;
      }

      /**
       * @brief Watch and write the clipboard until the connection is lost.
       *
       * @param on_change Receives each new item.
       * @param is_active Whether any stream is running.
       */
      void run(const std::function<void(content_t)> &on_change, const std::function<bool()> &is_active) {
        while (!finished_) {
          while (wl_display_prepare_read(display_) != 0) {
            if (wl_display_dispatch_pending(display_) < 0) {
              return;
            }
          }
          if (wl_display_flush(display_) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(display_);
            return;
          }
          std::array<pollfd, 2> fds {{
            {.fd = wl_display_get_fd(display_), .events = POLLIN, .revents = 0},
            {.fd = wake_, .events = POLLIN, .revents = 0},
          }};
          if (poll(fds.data(), fds.size(), changed_ ? 0 : -1) < 0 || !fds[0].revents) {
            wl_display_cancel_read(display_);
          } else if (wl_display_read_events(display_) < 0) {
            return;
          }
          if (wl_display_dispatch_pending(display_) < 0) {
            return;
          }

          if (auto content = take_pending()) {
            set_selection(std::move(*content));
          } else if (std::exchange(changed_, false) && offer_ && is_active()) {
            auto item = read_offer(offer_->formats, [this](const std::string &format, const std::size_t limit) {
              return receive(format, limit);
            });
            // A client's item that arrived meanwhile is newer.
            if (item && !has_pending()) {
              on_change(std::move(*item));
            }
          }
        }
      }

      /**
       * @brief Hand over an item to write. Callable from any thread.
       *
       * @param content Item to write; it replaces one that is still waiting.
       */
      void push(const content_t &content) {
        {
          const std::scoped_lock lock {mutex_};
          pending_ = content;
        }
        eventfd_write(wake_, 1);
      }

    private:
      struct offer_t {
        ~offer_t() {
          zwlr_data_control_offer_v1_destroy(handle);
        }

        zwlr_data_control_offer_v1 *handle;
        std::vector<std::string> formats;
      };

      struct source_t {
        ~source_t() {
          zwlr_data_control_source_v1_destroy(handle);
        }

        zwlr_data_control_source_v1 *handle;
        std::string body;
      };

      /**
       * @brief Let the compositor handle everything sent so far.
       *
       * @return False when it did not answer in time.
       */
      bool roundtrip() {
        bool done = false;
        auto *const callback = wl_display_sync(display_);
        static constexpr wl_callback_listener listener {.done = [](void *data, wl_callback *, std::uint32_t) {
          *static_cast<bool *>(data) = true;
        }};
        wl_callback_add_listener(callback, &listener, &done);
        const auto deadline = clock_t::now() + COMPOSITOR_TIMEOUT;
        while (!done && (wl_display_flush(display_) >= 0 || errno == EAGAIN) &&
               wait_for(wl_display_get_fd(display_), POLLIN, deadline) && wl_display_dispatch(display_) >= 0) {
        }
        wl_callback_destroy(callback);
        return done;
      }

      std::optional<content_t> take_pending() {
        eventfd_t count;
        eventfd_read(wake_, &count);
        const std::scoped_lock lock {mutex_};
        return std::exchange(pending_, std::nullopt);
      }

      bool has_pending() {
        const std::scoped_lock lock {mutex_};
        return pending_.has_value();
      }

      std::optional<std::string> receive(const std::string &format, const std::size_t limit) {
        std::array<int, 2> ends {};
        if (pipe2(ends.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
          return std::nullopt;
        }
        zwlr_data_control_offer_v1_receive(offer_->handle, format.c_str(), ends[1]);
        wl_display_flush(display_);
        close(ends[1]);

        return read_pipe(ends[0], limit);
      }

      void set_selection(content_t content) {
        if (!reencode(content)) {
          return;
        }
        auto source = std::make_unique<source_t>(zwlr_data_control_manager_v1_create_data_source(manager_), std::move(content.body));
        zwlr_data_control_source_v1_add_listener(source->handle, &source_listener, this);
        for (const auto *const format : formats_of(content.type)) {
          zwlr_data_control_source_v1_offer(source->handle, format);
        }
        zwlr_data_control_device_v1_set_selection(device_, source->handle);
        source_ = std::move(source);
        changed_ = false;  // what was there before is gone
      }

      static const wl_registry_listener registry_listener;
      static const zwlr_data_control_offer_v1_listener offer_listener;
      static const zwlr_data_control_device_v1_listener device_listener;
      static const zwlr_data_control_source_v1_listener source_listener;

      wl_display *display_ = nullptr;
      zwlr_data_control_manager_v1 *manager_ = nullptr;
      wl_seat *seat_ = nullptr;
      zwlr_data_control_device_v1 *device_ = nullptr;
      int wake_ = -1;
      bool finished_ = false;
      bool changed_ = false;
      std::unique_ptr<offer_t> announced_;  ///< Its formats are still arriving.
      std::unique_ptr<offer_t> offer_;  ///< What is in the clipboard.
      std::unique_ptr<source_t> source_;  ///< Our item, while it is in the clipboard.

      std::mutex mutex_;
      std::optional<content_t> pending_;
    };

    const wl_registry_listener connection_t::registry_listener {
      .global = [](void *data, wl_registry *registry, const std::uint32_t name, const char *interface, std::uint32_t) {
        auto *const self = static_cast<connection_t *>(data);
        if (!self->manager_ && (!std::strcmp(interface, zwlr_data_control_manager_v1_interface.name) || !std::strcmp(interface, EXT_MANAGER))) {
          // The standard protocol that replaced the wlroots one, and the only one in newer Plasma versions, has the same
          // messages: all that is ever sent is the name of the manager.
          self->manager_ = reinterpret_cast<zwlr_data_control_manager_v1 *>(
            wl_proxy_marshal_flags(
              reinterpret_cast<wl_proxy *>(registry),
              WL_REGISTRY_BIND,
              &zwlr_data_control_manager_v1_interface,
              1,
              0,
              name,
              interface,
              1,
              nullptr
            )
          );
        } else if (!self->seat_ && !std::strcmp(interface, wl_seat_interface.name)) {
          self->seat_ = static_cast<wl_seat *>(wl_registry_bind(registry, name, &wl_seat_interface, 1));
        }
      },
      .global_remove = [](void *, wl_registry *, std::uint32_t) {
      },
    };

    const zwlr_data_control_offer_v1_listener connection_t::offer_listener {
      .offer = [](void *data, zwlr_data_control_offer_v1 *, const char *format) {
        // One more than the limit is kept, for read_offer() to refuse it.
        if (auto &formats = static_cast<offer_t *>(data)->formats; formats.size() <= MAX_FORMATS) {
          formats.emplace_back(format);
        }
      },
    };

    const zwlr_data_control_device_v1_listener connection_t::device_listener {
      .data_offer = [](void *data, zwlr_data_control_device_v1 *, zwlr_data_control_offer_v1 *id) {
        auto *const self = static_cast<connection_t *>(data);
        self->announced_ = std::make_unique<offer_t>(id);
        zwlr_data_control_offer_v1_add_listener(id, &offer_listener, self->announced_.get());
      },
      .selection = [](void *data, zwlr_data_control_device_v1 *, zwlr_data_control_offer_v1 *id) {
        auto *const self = static_cast<connection_t *>(data);
        self->offer_ = id ? std::move(self->announced_) : nullptr;
        self->changed_ = true;
      },
      .finished = [](void *data, zwlr_data_control_device_v1 *) {
        static_cast<connection_t *>(data)->finished_ = true;
      },
      .primary_selection = [](void *data, zwlr_data_control_device_v1 *, zwlr_data_control_offer_v1 *) {
        static_cast<connection_t *>(data)->announced_.reset();  // the middle mouse button's
      },
    };

    const zwlr_data_control_source_v1_listener connection_t::source_listener {
      .send = [](void *data, zwlr_data_control_source_v1 *handle, const char *format, const int fd) {
        const auto &source = static_cast<connection_t *>(data)->source_;
        const bool is_current = source && source->handle == handle;
        if (format == std::string_view {marker}) {
          write_pipe("1", fd);
        } else {
          write_pipe(is_current ? std::string_view {source->body} : ""sv, fd);
        }
      },
      .cancelled = [](void *data, zwlr_data_control_source_v1 *handle) {
        if (auto &source = static_cast<connection_t *>(data)->source_; source && source->handle == handle) {
          source.reset();
        }
      },
    };

    std::mutex active_mutex;
    auto &active = *new std::shared_ptr<connection_t>;  ///< The connection in use. Never destroyed: its thread may outlive main().
  }  // namespace

  std::optional<std::string> read_pipe(const int fd, const std::size_t limit) {
    std::optional<std::string> data {std::in_place};
    const auto deadline = clock_t::now() + TRANSFER_TIMEOUT;
    std::array<char, 65536> buffer;
    while (true) {
      if (!wait_for(fd, POLLIN, deadline)) {
        data.reset();
        break;
      }
      const auto size = read(fd, buffer.data(), buffer.size());
      if (size == 0) {
        break;
      }
      if (size < 0 && (errno == EAGAIN || errno == EINTR)) {
        continue;
      }
      if (size < 0 || data->size() + size > limit) {
        data.reset();
        break;
      }
      data->append(buffer.data(), size);
    }
    close(fd);
    return data;
  }

  bool write_pipe(const std::string_view data, const int fd) {
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    auto rest = data;
    while (!rest.empty() && wait_for(fd, POLLOUT, clock_t::now() + TRANSFER_TIMEOUT)) {
      if (const auto size = ::write(fd, rest.data(), rest.size()); size >= 0) {
        rest.remove_prefix(size);
      } else if (errno != EAGAIN && errno != EINTR) {
        break;
      }
    }
    close(fd);
    return rest.empty();
  }

  void block_sigpipe() {
    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &blocked, nullptr);
  }

  bool reencode(content_t &content) {
    if (content.type == text_type) {
      return true;
    }
    const auto mime = compose(content);
    QBuffer png;
    if (!mime || !qvariant_cast<QImage>(mime->imageData()).save(&png, "PNG")) {
      return false;
    }
    content.body = png.data().toStdString();
    return true;
  }

  std::vector<const char *> formats_of(const std::string_view type) {
    std::vector<const char *> formats {marker};
    if (type == text_type) {
      formats.insert(formats.end(), TEXT_FORMATS.begin(), TEXT_FORMATS.end());
    } else {
      formats.push_back(png_type);
    }
    return formats;
  }

  std::optional<content_t> read_offer(const std::vector<std::string> &formats, const fetch_t &fetch) {
    const auto offers = [&formats](const std::string_view format) {
      return std::ranges::contains(formats, format);
    };

    // Past the limit, the marker or the hint may be among the missing ones.
    if (formats.size() > MAX_FORMATS || offers(marker)) {
      return std::nullopt;
    }
    // Whatever cannot be read here could be a password or a file.
    if (offers(password_hint)) {
      if (const auto hint = fetch(password_hint, 64); !hint || hint->empty() || *hint == "secret") {
        return std::nullopt;
      }
    }
    if (offers("text/uri-list")) {
      const auto urls = fetch("text/uri-list", max_body_size);
      if (!urls || urls->empty() || urls->starts_with("file:") || urls->contains("\nfile:")) {
        return std::nullopt;
      }
    }

    if (const auto format = std::ranges::find_if(TEXT_FORMATS, offers); format != TEXT_FORMATS.end()) {
      auto text = fetch(*format, max_body_size);
      if (!text) {
        return std::nullopt;
      }
      if (!text->empty()) {
        return content_t {text_type, std::move(*text)};
      }
    }
    if (offers(png_type)) {
      // Its size in pixels is checked with the item, before anything decodes it.
      if (auto png = fetch(png_type, max_body_size); png && !png->empty()) {
        return content_t {png_type, std::move(*png)};
      }
    }
    return std::nullopt;
  }

  bool lacks_data_control() {
    return connection_t {}.connect() == session_e::unsupported;
  }

  session_e start(std::function<void(content_t)> on_change, std::function<bool()> is_active) {
    {
      const std::scoped_lock lock {active_mutex};
      if (active) {
        return session_e::shared;
      }
    }
    // A session does not gain the protocol, and each client's request gets here.
    static bool is_unsupported = false;
    if (is_unsupported) {
      return session_e::unsupported;
    }
    auto connection = std::make_shared<connection_t>();
    if (const auto session = connection->connect(); session != session_e::shared) {
      is_unsupported = session == session_e::unsupported;
      return session;
    }
    {
      const std::scoped_lock lock {active_mutex};
      active = connection;
    }
    std::thread {[connection, on_change = std::move(on_change), is_active = std::move(is_active)]() {
      block_sigpipe();
      connection->run(on_change, is_active);
      {
        const std::scoped_lock lock {active_mutex};
        active.reset();
      }
      BOOST_LOG(warning) << "Lost the Wayland session: the clipboard is not shared until a client asks again"sv;
    }}.detach();
    return session_e::shared;
  }

  bool write(const content_t &content) {
    const std::scoped_lock lock {active_mutex};
    if (active) {
      active->push(content);
    }
    return active != nullptr;
  }
}  // namespace remote_ultra::clipboard::wayland

#else
  // standard includes
  #include <cstdlib>

namespace remote_ultra::clipboard::wayland {
  session_e start(std::function<void(content_t)>, std::function<bool()>) {
    return std::getenv("WAYLAND_DISPLAY") ? session_e::unsupported : session_e::none;
  }

  bool write(const content_t &) {
    return false;
  }
}  // namespace remote_ultra::clipboard::wayland

#endif
