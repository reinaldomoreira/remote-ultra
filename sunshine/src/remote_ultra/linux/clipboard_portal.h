/**
 * @file src/remote_ultra/linux/clipboard_portal.h
 * @brief Clipboard of a Wayland session without a data-control protocol (GNOME), through the remote desktop portal.
 *
 * The portal shares the clipboard as part of a remote desktop session, for which it asks the user of the host. The
 * portal capture already has such sessions, so it asks for both in one question and lends them; with any other capture
 * the clipboard opens its own, once a client wants it.
 */
#pragma once

// standard includes
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

// local includes
#include "src/remote_ultra/clipboard_desktop.h"

typedef struct _GDBusConnection GDBusConnection;
typedef struct _GVariant GVariant;

namespace remote_ultra::clipboard::portal {
  struct session_t;

  /**
   * @brief Share the clipboard while a stream uses it, asking the user the first time. Call it for each request of a
   * client that may use the clipboard: that is what tells that somebody wants it.
   *
   * @param on_change Called with each new item, except those written by write().
   * @param is_active Whether any stream may use the clipboard; its session ends once it returns false.
   * @return False when there is no such portal or the user refused.
   */
  bool start(std::function<void(content_t)> on_change, std::function<bool()> is_active);

  /**
   * @brief Replace the clipboard, now or once the user allows it. Callable from any thread.
   *
   * @param content Item to write.
   * @return False when this clipboard is not in use.
   */
  bool write(const content_t &content);

  /**
   * @brief Forget the user's answer, so that they are asked again.
   *
   * @param directory Directory of the host's configuration.
   * @return False when it could not be deleted.
   */
  bool forget(const std::filesystem::path &directory);

  /**
   * @brief Clipboard of a remote desktop session of the portal capture.
   */
  class loan_t {
  public:
    ~loan_t();

    /**
     * @brief Add the clipboard to what the session asks the user for. Call before it starts.
     *
     * @param connection Connection that owns the session.
     * @param session Object path of the session.
     */
    void request(GDBusConnection *connection, const std::string &session);

    /**
     * @brief Lend the session, if it got the clipboard.
     *
     * @param results What the portal answered to its start.
     * @param is_restored Whether an earlier answer of the user was used, which may be older than this question.
     */
    void started(GVariant *results, bool is_restored);

  private:
    void answered();
    void end();

    std::shared_ptr<session_t> session_;
    bool is_asking_ = false;  ///< Whether the session waits for the user.
  };
}  // namespace remote_ultra::clipboard::portal
