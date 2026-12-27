/**
 * @file src/remote_ultra/sign_out.h
 * @brief Tells our clients that a stream ends because the person signed out of Windows, so that they open it again.
 */
#pragma once

// standard includes
#include <atomic>
#include <cstdint>

// local includes
#include "access.h"

namespace remote_ultra::sign_out {
  constexpr std::uint32_t reason = 0xA0520002;  ///< Same as HOST_SIGNED_OUT in moonlight-qt/app/remote_ultra/reconnect.h.
  constexpr auto launch_argument = "remoteUltraSignOut";  ///< Sent by a client that knows the reason.

  inline std::atomic_bool in_progress;  ///< Whether this host ends because of a sign-out.

  /**
   * @brief Tell a sign-out from a shutdown, a restart and a request to close.
   *
   * Microsoft doesn't say what a shutdown with Fast Startup reports. If it looks like a sign-out, our clients look for this
   * host for 2 minutes in vain.
   *
   * @param ending `wParam` of `WM_ENDSESSION`: zero when something kept the session open.
   * @param flags `lParam` of `WM_ENDSESSION`.
   * @return Whether the person signs out.
   */
  constexpr bool is_sign_out(const std::uintptr_t ending, const std::intptr_t flags) {
    constexpr std::intptr_t endsession_logoff = 0x80000000;
    return ending && (flags & endsession_logoff);
  }

  /**
   * @brief Decide whether a client must be told about the sign-out.
   *
   * @param signing_out Whether the host ends because of a sign-out.
   * @param understood Whether the client knows the reason; to others it would be an error.
   * @param level What the client may do now: one that lost its access stays out.
   * @return Whether to send `reason` instead of any other.
   */
  constexpr bool must_tell(const bool signing_out, const bool understood, const access::level_e level) {
    return signing_out && understood && level != access::level_e::none;
  }
}  // namespace remote_ultra::sign_out
