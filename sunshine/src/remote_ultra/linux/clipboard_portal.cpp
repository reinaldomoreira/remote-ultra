/**
 * @file src/remote_ultra/linux/clipboard_portal.cpp
 * @brief Clipboard of a Wayland session without a data-control protocol (GNOME), through the remote desktop portal.
 *
 * https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Clipboard.html
 */
// this include
#include "clipboard_portal.h"

// standard includes
#include <utility>

// local includes
#include "src/logging.h"

#if defined SUNSHINE_BUILD_PORTAL && defined SUNSHINE_BUILD_WAYLAND && defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // standard includes
  #include <algorithm>
  #include <array>
  #include <chrono>
  #include <cstdint>
  #include <filesystem>
  #include <format>
  #include <fstream>
  #include <memory>
  #include <mutex>
  #include <optional>
  #include <string_view>
  #include <thread>
  #include <vector>

  // lib includes
  #include <gio/gio.h>
  #include <gio/gunixfdlist.h>

  // local includes
  #include "clipboard_wayland.h"
  #include "src/config.h"
  #include "src/platform/common.h"

using namespace std::literals;

namespace remote_ultra::clipboard::portal {
  /**
   * @brief Remote desktop session of the portal.
   */
  struct session_t {
    session_t(GDBusConnection *connection, std::string path):
        connection {connection},
        path {std::move(path)} {
      g_object_ref(connection);
    }

    session_t(const session_t &) = delete;
    session_t &operator=(const session_t &) = delete;

    ~session_t() {
      g_object_unref(connection);
    }

    GDBusConnection *connection;  ///< Connection that owns the session.
    std::string path;  ///< Object path.
  };

  namespace {
    constexpr auto BUS_NAME = "org.freedesktop.portal.Desktop";
    constexpr auto OBJECT_PATH = "/org/freedesktop/portal/desktop";
    constexpr auto CLIPBOARD = "org.freedesktop.portal.Clipboard";
    constexpr auto REMOTE_DESKTOP = "org.freedesktop.portal.RemoteDesktop";

    constexpr auto CALL_TIMEOUT = 25s;  ///< The first call may have to start the portal.
    constexpr auto RETRY_INTERVAL = 5s;
    constexpr auto REFUSED = "refused"sv;  ///< Kept in the place of the token.

    constexpr std::uint32_t POINTER = 2;  ///< GNOME needs a device in the session to remember it. Never used.
    constexpr std::uint32_t UNTIL_REVOKED = 2;

    // Responses of the portal
    constexpr std::uint32_t SUCCESS = 0;
    constexpr std::uint32_t CANCELLED = 1;
    constexpr std::uint32_t FAILED = 2;

    using clock_t = std::chrono::steady_clock;
    using variant_t = std::unique_ptr<GVariant, decltype([](GVariant *variant) {
                                        g_variant_unref(variant);
                                      })>;

    /**
     * @brief What the clipboard's thread shares with the others.
     */
    struct state_t {
      std::mutex mutex;
      GMainContext *const context = g_main_context_new();  ///< Events of the clipboard's thread.
      std::vector<std::shared_ptr<session_t>> lent;  ///< Sessions of the capture that have the clipboard.
      bool is_with_capture = false;  ///< Whether the capture's sessions have the clipboard: there is nothing left to ask.
      int capture_questions = 0;  ///< Questions of the capture that are open and include the clipboard.
      bool is_unavailable = false;  ///< Whether no such portal answered to the clipboard's thread.
      bool is_running = false;  ///< Whether the clipboard's thread runs.
      bool is_wanted = false;  ///< Whether a client asked for the clipboard since that thread last looked.
      std::optional<content_t> pending;  ///< Item to write.
    };

    /**
     * @brief Access the process-wide state.
     *
     * @return State that is never destroyed: threads may outlive static objects.
     */
    state_t &state() {
      static auto *instance = new state_t;  // NOSONAR(cpp:S5025): intentionally leaked
      return *instance;
    }

    constexpr auto ANSWER_FILE = "portal_clipboard";

    /**
     * @brief Read the user's answer.
     *
     * @return Token that restores the session, REFUSED, or empty when they were not asked yet.
     */
    std::string load_answer() {
      std::string answer;
      std::ifstream file {platf::appdata() / ANSWER_FILE};
      std::getline(file, answer);
      return answer;
    }

    void save_answer(const std::string_view answer) {
      std::ofstream file {platf::appdata() / ANSWER_FILE};
      file << answer;
      if (!file.flush()) {
        BOOST_LOG(warning) << "Could not save the answer about the clipboard: this desktop's user will be asked again"sv;
      }
    }

    /**
     * @brief Call a method of the portal.
     *
     * @param connection Connection to use.
     * @param interface Interface of the method.
     * @param method Name of the method.
     * @param parameters Its parameters.
     * @param fds Receives the file descriptors of the answer, if not null.
     * @return The answer, or null.
     */
    variant_t call(GDBusConnection *connection, const char *interface, const char *method, GVariant *parameters, GUnixFDList **fds = nullptr) {
      g_autoptr(GError) error = nullptr;
      variant_t answer {g_dbus_connection_call_with_unix_fd_list_sync(
        connection,
        BUS_NAME,
        OBJECT_PATH,
        interface,
        method,
        parameters,
        nullptr,
        G_DBUS_CALL_FLAGS_NONE,
        std::chrono::milliseconds {CALL_TIMEOUT}.count(),
        nullptr,
        fds,
        nullptr,
        &error
      )};
      if (!answer) {
        BOOST_LOG(debug) << "Clipboard portal: "sv << method << ": "sv << error->message;
      }
      return answer;
    }

    /**
     * @brief Take the pipe that a method of the clipboard answers with.
     *
     * @param connection Connection to use.
     * @param method Name of the method.
     * @param parameters Its parameters.
     * @return The pipe, or -1.
     */
    int call_for_pipe(GDBusConnection *connection, const char *method, GVariant *parameters) {
      g_autoptr(GUnixFDList) fds = nullptr;
      const auto answer = call(connection, CLIPBOARD, method, parameters, &fds);
      if (!answer || !fds || !g_variant_is_of_type(answer.get(), G_VARIANT_TYPE("(h)"))) {
        return -1;
      }
      gint32 index;
      g_variant_get(answer.get(), "(h)", &index);
      return g_unix_fd_list_get(fds, index, nullptr);
    }

    /**
     * @brief Shares the clipboard while a stream uses it. Only for its own thread.
     */
    class sharer_t {
    public:
      sharer_t(const std::function<void(content_t)> &on_change, const std::function<bool()> &is_active):
          on_change_ {on_change},
          is_active_ {is_active} {
      }

      sharer_t(const sharer_t &) = delete;
      sharer_t &operator=(const sharer_t &) = delete;

      ~sharer_t() {
        close_own();
      }

      void run() {
        auto &shared = state();
        while (is_active_()) {
          std::shared_ptr<session_t> lent;
          bool is_with_capture;
          bool is_asking;
          {
            const std::scoped_lock lock {shared.mutex};
            // The one in use as long as it lasts: another would start by missing what is copied meanwhile.
            if (std::ranges::contains(shared.lent, session_)) {
              lent = session_;
            } else if (!shared.lent.empty()) {
              lent = shared.lent.back();
            }
            is_with_capture = shared.is_with_capture;
            is_asking = shared.capture_questions > 0;
          }
          if (is_with_capture) {
            if (session_ != lent) {
              close_own();
              if (lent) {
                attach(lent->connection, lent->path);
                session_ = lent;
                skip_present();
              }
            }
          } else if (!session_ && can_open_ && !is_asking && clock_t::now() >= next_try_) {
            open_own();
          } else if (session_ && is_closed_) {
            // GNOME refuses new sessions while it is locked, so if one is possible it was the user who ended this one.
            close_own();
            can_open_ = !connect_own() || !create_own();
            close_own();
          }

          if (session_) {
            transfer();
          }
          g_main_context_iteration(shared.context, !session_ || (!is_changed_ && !has_pending()));
        }
      }

    private:
      using signal_t = void (sharer_t::*)(GVariant *);

      static bool has_pending() {
        const std::scoped_lock lock {state().mutex};
        return state().pending.has_value();
      }

      /**
       * @brief Call a member with the parameters of each signal.
       *
       * @param connection Connection that receives the signal.
       * @param interface Interface of the signal.
       * @param signal Its name.
       * @param path Object that sends it.
       * @return Subscription.
       */
      template<signal_t MEMBER>
      guint subscribe(GDBusConnection *connection, const char *interface, const char *signal, const char *path) {
        return g_dbus_connection_signal_subscribe(
          connection,
          BUS_NAME,
          interface,
          signal,
          path,
          nullptr,
          G_DBUS_SIGNAL_FLAGS_NONE,
          [](GDBusConnection *, const char *, const char *, const char *, const char *, GVariant *parameters, void *self) {
            (static_cast<sharer_t *>(self)->*MEMBER)(parameters);
          },
          this,
          nullptr
        );
      }

      /**
       * @brief Listen to the clipboard of a session.
       *
       * @param connection Connection that owns the session.
       * @param path Object path of the session.
       */
      void attach(GDBusConnection *connection, const std::string &path) {
        listening_ = std::make_shared<session_t>(connection, path);
        subscriptions_ = {
          subscribe<&sharer_t::on_owner_changed>(connection, CLIPBOARD, "SelectionOwnerChanged", OBJECT_PATH),
          subscribe<&sharer_t::on_transfer>(connection, CLIPBOARD, "SelectionTransfer", OBJECT_PATH),
          subscribe<&sharer_t::on_closed>(connection, "org.freedesktop.portal.Session", "Closed", path.c_str()),
        };
        is_closed_ = false;
      }

      void detach() {
        if (listening_) {
          for (const auto subscription : subscriptions_) {
            g_dbus_connection_signal_unsubscribe(listening_->connection, subscription);
          }
        }
        listening_.reset();
        session_.reset();
        is_changed_ = false;
      }

      /**
       * @brief Ignore what already is in the clipboard, which GNOME announces right after the start.
       */
      void skip_present() {
        // It is announced before the answer to any request that comes later, even to one that fails.
        if (const auto fd = call_for_pipe(session_->connection, "SelectionRead", g_variant_new("(os)", session_->path.c_str(), marker)); fd >= 0) {
          close(fd);
        }
        take_events();
        is_changed_ = false;
      }

      static void take_events() {
        while (g_main_context_iteration(state().context, FALSE)) {
        }
      }

      /**
       * @brief Send a request of the remote desktop portal and wait for its response.
       *
       * @param method Name of the method.
       * @param options Its options.
       * @param format Format of the parameters, with a last one for the options.
       * @param parameters The parameters before the options.
       * @return Response code, and results if there is a response.
       */
      template<class... Args>
      std::pair<std::uint32_t, variant_t> request(const char *method, GVariantDict *options, const char *format, Args... parameters) {
        const auto token = std::format("remote_ultra_{}", ++request_count_);
        g_variant_dict_insert(options, "handle_token", "s", token.c_str());

        // The response may come before the answer to the call, so the path is the one that the token leads to.
        std::string sender {g_dbus_connection_get_unique_name(own_) + 1};
        std::ranges::replace(sender, '.', '_');
        const auto path = std::format("{}/request/{}/{}", OBJECT_PATH, sender, token);
        response_.reset();
        const auto subscription = subscribe<&sharer_t::on_response>(own_, "org.freedesktop.portal.Request", "Response", path.c_str());
        const auto answer = call(own_, REMOTE_DESKTOP, method, g_variant_new(format, parameters..., g_variant_dict_end(options)));
        // The user takes as long as they need, and the end of the stream takes the question away.
        while (answer && !response_ && !is_closed_ && !g_dbus_connection_is_closed(own_) && is_active_()) {
          g_main_context_iteration(state().context, TRUE);
        }
        g_dbus_connection_signal_unsubscribe(own_, subscription);

        if (!response_) {
          return {FAILED, nullptr};
        }
        std::uint32_t code;
        GVariant *results;
        g_variant_get(response_.get(), "(u@a{sv})", &code, &results);
        return {code, variant_t {results}};
      }

      /**
       * @brief Open a connection for a session of our own.
       *
       * @return False when there is no bus.
       */
      bool connect_own() {
        g_autofree char *address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
        if (address) {
          // Not the shared connection, which ends the process if it is lost.
          constexpr auto flags = G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION;
          own_ = g_dbus_connection_new_for_address_sync(address, static_cast<GDBusConnectionFlags>(flags), nullptr, nullptr, nullptr);
        }
        return own_ != nullptr;
      }

      /**
       * @brief Create a session of our own and listen to it.
       *
       * @return False when the portal does not allow it now.
       */
      bool create_own() {
        is_closed_ = false;
        g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(nullptr);
        g_variant_dict_insert(&options, "session_handle_token", "s", "remote_ultra");
        const auto [code, results] = request("CreateSession", &options, "(@a{sv})");
        const char *path = nullptr;
        if (code != SUCCESS || !g_variant_lookup(results.get(), "session_handle", "&s", &path)) {
          return false;
        }
        attach(own_, path);
        return true;
      }

      /**
       * @brief End our own session, or its request, by leaving the bus.
       */
      void close_own() {
        detach();
        if (own_) {
          g_dbus_connection_close_sync(own_, nullptr, nullptr);
          g_clear_object(&own_);
        }
      }

      void open_own() {
        if (!try_open_own()) {
          close_own();
          next_try_ = clock_t::now() + RETRY_INTERVAL;
        }
      }

      /**
       * @brief Open a session of our own with the clipboard, asking the user if they did not answer yet.
       *
       * @return False when there is none; `can_open_` tells whether to try again.
       */
      bool try_open_own() {
        if (!connect_own()) {
          return false;
        }
        if (!call(own_, "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", CLIPBOARD, "version"))) {
          BOOST_LOG(warning) << "The clipboard is not shared: this Wayland session has neither a data-control protocol nor a portal for it"sv;
          can_open_ = false;
          const std::scoped_lock lock {state().mutex};
          state().is_unavailable = true;
          return false;
        }
        if (!create_own()) {
          return false;
        }

        const auto token = load_answer();
        if (token == REFUSED) {
          can_open_ = false;  // in the capture's question, since start() looked
          return false;
        }
        g_auto(GVariantDict) devices = G_VARIANT_DICT_INIT(nullptr);
        g_variant_dict_insert(&devices, "types", "u", POINTER);
        g_variant_dict_insert(&devices, "persist_mode", "u", UNTIL_REVOKED);
        if (!token.empty()) {
          g_variant_dict_insert(&devices, "restore_token", "s", token.c_str());
        }
        const auto *const path = listening_->path.c_str();
        if (request("SelectDevices", &devices, "(o@a{sv})", path).first != SUCCESS ||
            !call(own_, CLIPBOARD, "RequestClipboard", g_variant_new("(oa{sv})", path, nullptr))) {
          // Without the token, should it be the reason.
          can_open_ = is_closed_ || (!token.empty() && forget(platf::appdata()));
          return false;
        }

        if (token.empty()) {
          BOOST_LOG(info) << "Asking this desktop's user to share the clipboard"sv;
        }
        // Once per stream unless it succeeds: each try can open a question.
        can_open_ = false;
        g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(nullptr);
        const auto [code, results] = request("Start", &options, "(os@a{sv})", path, "");
        gboolean is_enabled = FALSE;
        if (code == SUCCESS) {
          g_variant_lookup(results.get(), "clipboard_enabled", "b", &is_enabled);
        }
        if (code == CANCELLED || (code == SUCCESS && !is_enabled)) {
          save_answer(REFUSED);
        }
        if (!is_enabled) {
          return false;
        }
        can_open_ = true;
        // Empty if the user does not want it remembered.
        const char *new_token = "";
        g_variant_lookup(results.get(), "restore_token", "&s", &new_token);
        if (token != new_token) {
          save_answer(new_token);
        }
        session_ = listening_;
        skip_present();
        return true;
      }

      void on_response(GVariant *parameters) {
        if (!response_ && g_variant_is_of_type(parameters, G_VARIANT_TYPE("(ua{sv})"))) {
          response_.reset(g_variant_ref(parameters));
        }
      }

      void on_closed(GVariant *) {
        is_closed_ = true;
      }

      void on_owner_changed(GVariant *parameters) {
        if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(oa{sv})"))) {
          return;
        }
        const char *path;
        g_autoptr(GVariant) options = nullptr;
        g_variant_get(parameters, "(&o@a{sv})", &path, &options);
        if (path != listening_->path) {
          return;
        }
        gboolean is_ours = FALSE;
        g_variant_lookup(options, "session_is_owner", "b", &is_ours);
        formats_.clear();
        // GNOME 46 puts the list in a tuple.
        variant_t formats {g_variant_lookup_value(options, "mime_types", nullptr)};
        if (formats && g_variant_is_of_type(formats.get(), G_VARIANT_TYPE("(as)"))) {
          formats.reset(g_variant_get_child_value(formats.get(), 0));
        }
        if (formats && g_variant_is_of_type(formats.get(), G_VARIANT_TYPE_STRING_ARRAY)) {
          GVariantIter iterator;
          g_variant_iter_init(&iterator, formats.get());
          const char *format;
          while (g_variant_iter_next(&iterator, "&s", &format)) {
            formats_.emplace_back(format);
          }
        }
        is_changed_ = !is_ours;
      }

      void on_transfer(GVariant *parameters) {
        if (!g_variant_is_of_type(parameters, G_VARIANT_TYPE("(osu)"))) {
          return;
        }
        const char *path;
        const char *format;
        std::uint32_t serial;
        g_variant_get(parameters, "(&o&su)", &path, &format, &serial);
        if (path != listening_->path) {
          return;
        }
        const auto fd = call_for_pipe(listening_->connection, "SelectionWrite", g_variant_new("(ou)", path, serial));
        const bool is_sent = fd >= 0 && wayland::write_pipe(format == std::string_view {marker} ? "1"sv : body_, fd);
        call(listening_->connection, CLIPBOARD, "SelectionWriteDone", g_variant_new("(oub)", path, serial, is_sent));
      }

      /**
       * @brief Write the item that waits for it, or read the one that was copied.
       */
      void transfer() {
        std::optional<content_t> pending;
        {
          const std::scoped_lock lock {state().mutex};
          pending = std::exchange(state().pending, std::nullopt);
        }
        if (pending) {
          set_selection(std::move(*pending));
        } else if (std::exchange(is_changed_, false) && is_active_()) {
          auto item = wayland::read_offer(formats_, [this](const std::string &format, const std::size_t limit) -> std::optional<std::string> {
            const auto fd = call_for_pipe(session_->connection, "SelectionRead", g_variant_new("(os)", session_->path.c_str(), format.c_str()));
            return fd >= 0 ? wayland::read_pipe(fd, limit) : std::nullopt;
          });
          // The portal reads what is there now: without this, a password copied after those formats were announced.
          take_events();
          // A client's item that arrived meanwhile is newer.
          if (item && !is_changed_ && !has_pending()) {
            on_change_(std::move(*item));
          }
        }
      }

      void set_selection(content_t content) {
        if (!wayland::reencode(content)) {
          return;
        }
        body_ = std::move(content.body);
        const auto formats = wayland::formats_of(content.type);
        g_auto(GVariantDict) options = G_VARIANT_DICT_INIT(nullptr);
        g_variant_dict_insert_value(&options, "mime_types", g_variant_new_strv(formats.data(), static_cast<gssize>(formats.size())));
        call(session_->connection, CLIPBOARD, "SetSelection", g_variant_new("(o@a{sv})", session_->path.c_str(), g_variant_dict_end(&options)));
        is_changed_ = false;  // what was there before is gone
      }

      const std::function<void(content_t)> &on_change_;
      const std::function<bool()> &is_active_;

      GDBusConnection *own_ = nullptr;  ///< Connection of our own session.
      bool can_open_ = true;  ///< Whether to try to open a session of our own.
      clock_t::time_point next_try_;
      unsigned request_count_ = 0;
      variant_t response_;

      std::shared_ptr<session_t> listening_;  ///< Session whose signals arrive.
      std::shared_ptr<session_t> session_;  ///< The same, once it can be used.
      std::array<guint, 3> subscriptions_ {};
      bool is_closed_ = false;
      bool is_changed_ = false;
      std::vector<std::string> formats_;  ///< Formats of what was copied.
      std::string body_;  ///< Our item.
    };
  }  // namespace

  bool start(std::function<void(content_t)> on_change, std::function<bool()> is_active) {
    if (load_answer() == REFUSED) {
      // Once: clients keep asking.
      if (static bool is_logged = false; !std::exchange(is_logged, true)) {
        BOOST_LOG(info) << "The clipboard is not shared: this desktop's user refused. "
                           "\"Reset XDG Portal Capture\" on the troubleshooting page asks again"sv;
      }
      return false;
    }
    const std::scoped_lock lock {state().mutex};
    if (state().is_unavailable) {
      return false;
    }
    state().is_wanted = true;
    if (!std::exchange(state().is_running, true)) {
      std::thread {[on_change = std::move(on_change), is_active = std::move(is_active)]() {
        wayland::block_sigpipe();
        auto *const context = state().context;
        g_main_context_push_thread_default(context);
        // The end of the streams has no event.
        auto *const tick = g_timeout_source_new(1000);
        g_source_set_callback(tick, G_SOURCE_FUNC(+[](void *) -> gboolean {
                                return G_SOURCE_CONTINUE;
                              }),
                              nullptr,
                              nullptr);
        g_source_attach(tick, context);
        for (bool is_wanted = true; is_wanted;) {
          sharer_t {on_change, is_active}.run();
          const std::scoped_lock lock {state().mutex};
          is_wanted = std::exchange(state().is_wanted, false);
          state().is_unavailable = false;
          if (!is_wanted) {
            state().is_running = false;
            state().pending.reset();
            // Before another thread can start: only one at a time can have the context.
            g_source_destroy(tick);
            g_source_unref(tick);
            g_main_context_pop_thread_default(context);
          }
        }
      }}.detach();
    }
    return true;
  }

  bool write(const content_t &content) {
    const std::scoped_lock lock {state().mutex};
    if (!state().is_running) {
      return false;
    }
    state().pending = content;
    g_main_context_wakeup(state().context);
    return true;
  }

  bool forget(const std::filesystem::path &directory) {
    std::error_code error;
    std::filesystem::remove(directory / ANSWER_FILE, error);
    return !error;
  }

  loan_t::~loan_t() {
    end();
  }

  void loan_t::request(GDBusConnection *connection, const std::string &session) {
    end();
    // The other desktops share their clipboard without a question.
    if (config::input.keyboard && load_answer() != REFUSED && wayland::lacks_data_control() &&
        call(connection, CLIPBOARD, "RequestClipboard", g_variant_new("(oa{sv})", session.c_str(), nullptr))) {
      session_ = std::make_shared<session_t>(connection, session);
      is_asking_ = true;
      const std::scoped_lock lock {state().mutex};
      ++state().capture_questions;
    }
  }

  void loan_t::answered() {
    if (std::exchange(is_asking_, false)) {
      const std::scoped_lock lock {state().mutex};
      --state().capture_questions;
    }
  }

  void loan_t::started(GVariant *results, const bool is_restored) {
    if (!session_) {
      return;
    }
    gboolean is_enabled = FALSE;
    g_variant_lookup(results, "clipboard_enabled", "b", &is_enabled);
    if (is_enabled) {
      {
        const std::scoped_lock lock {state().mutex};
        state().is_with_capture = true;
        state().lent.push_back(session_);
        g_main_context_wakeup(state().context);
      }
      answered();
      return;
    }
    session_.reset();
    if (!is_restored) {
      save_answer(REFUSED);
    }
    answered();
  }

  void loan_t::end() {
    answered();
    if (session_) {
      const std::scoped_lock lock {state().mutex};
      std::erase(state().lent, session_);
      g_main_context_wakeup(state().context);
    }
    session_.reset();
  }
}  // namespace remote_ultra::clipboard::portal

#else

namespace remote_ultra::clipboard::portal {
  bool start(std::function<void(content_t)>, std::function<bool()>) {
    // Once: clients keep asking.
    if (static bool is_logged = false; !std::exchange(is_logged, true)) {
      BOOST_LOG(warning) << "The clipboard is not shared: this Wayland session lacks a data-control protocol, and this build has no portal support";
    }
    return false;
  }

  bool write(const content_t &) {
    return false;
  }

  bool forget(const std::filesystem::path &) {
    return true;
  }

  loan_t::~loan_t() = default;

  void loan_t::request(GDBusConnection *, const std::string &) {
  }

  void loan_t::started(GVariant *, bool) {
  }

  void loan_t::end() {
  }
}  // namespace remote_ultra::clipboard::portal

#endif
