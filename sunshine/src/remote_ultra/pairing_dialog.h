/**
 * @file src/remote_ultra/pairing_dialog.h
 * @brief Window that approves pairing requests on the host, without the web UI.
 */
#pragma once

#if defined(SUNSHINE_TRAY) && SUNSHINE_TRAY >= 1

  // standard includes
  #include <functional>
  #include <memory>
  #include <string>
  #include <string_view>
  #include <vector>

  // local includes
  #include "src/nvhttp.h"

class QDialog;

namespace remote_ultra::pairing {
  /**
   * @brief Decide which request is selected after the list of requests changed.
   *
   * @param requests Requests waiting for approval.
   * @param chosen Request the user chose, or empty when they chose none.
   * @param may_preselect Whether a lone request may be selected for the user.
   * @return Identifier of the request to select, or empty for none.
   */
  std::string select_request(const std::vector<nvhttp::pending_pairing_t> &requests, std::string_view chosen, bool may_preselect);

  /**
   * @brief Make a device name sent by an unauthenticated client safe to show and store.
   *
   * @param name Name sent by the client.
   * @return Short, single-line, non-empty name without control or direction characters.
   */
  std::string display_name(std::string_view name);

  /**
   * @brief Create the pairing window, hidden. Call it on the Qt thread.
   *
   * @param is_streaming Whether a remote user could be controlling this computer. Must not wait for the Qt thread.
   * @return The window.
   */
  std::unique_ptr<QDialog> make_dialog(std::function<bool()> is_streaming);

  /**
   * @brief Show the only pairing window and bring it to the front. Call it on the Qt thread.
   */
  void open_pairing_dialog();
}  // namespace remote_ultra::pairing

#endif
