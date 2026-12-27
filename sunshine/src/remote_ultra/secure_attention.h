/**
 * @file src/remote_ultra/secure_attention.h
 * @brief Presses Ctrl+Alt+Del on a Windows host for a client with full access.
 */
#pragma once

// standard includes
#include <cstdint>
#include <functional>
#include <optional>

// lib includes
#include <Simple-Web-Server/server_http.hpp>

// local includes
#include "src/nvhttp.h"

namespace remote_ultra::secure_attention {
  // Values of Windows' policy SoftwareSASGeneration
  constexpr std::uint32_t SERVICES = 1;  ///< Only services may press Ctrl+Alt+Del.
  constexpr std::uint32_t SERVICES_AND_EASE_OF_ACCESS = 3;  ///< The one we write: without a policy, Ease of Access programs may on the secure desktop, and must not lose that.

  /**
   * @brief Check whether the policy lets our service press Ctrl+Alt+Del.
   *
   * @param policy Value of SoftwareSASGeneration, if set.
   * @return True for "Services" and for "Services and Ease of Access applications".
   */
  constexpr bool allows_services(std::optional<std::uint32_t> policy) {
    return policy == SERVICES || policy == SERVICES_AND_EASE_OF_ACCESS;
  }

  /**
   * @brief What to do with the policy when the host starts.
   */
  enum class policy_action_e {
    keep,  ///< Nothing.
    write,  ///< Set it to `SERVICES_AND_EASE_OF_ACCESS` and remember that it was not set before.
    remove,  ///< Remove the value that we wrote.
    forget  ///< It is no longer the value that we wrote: leave it to whoever changed it.
  };

  /**
   * @brief Decide what to do with the policy. A value that somebody else set always stays.
   *
   * @param wanted Whether the owner turned the option on.
   * @param policy Value of SoftwareSASGeneration, if set.
   * @param ours Whether we wrote it.
   * @return The action.
   */
  constexpr policy_action_e decide(bool wanted, std::optional<std::uint32_t> policy, bool ours) {
    using enum policy_action_e;
    if (wanted && !policy) {
      return write;
    }
    if (ours && policy != SERVICES_AND_EASE_OF_ACCESS) {
      return forget;
    }
    return ours && !wanted ? remove : keep;
  }

  /**
   * @brief Check whether this host can press Ctrl+Alt+Del now. The policy may change while it runs.
   *
   * @return True on Windows, run by our service, with the option on and a policy that allows it.
   */
  bool is_available();

  /**
   * @brief Press Ctrl+Alt+Del. Windows does not tell whether it did.
   *
   * @return Whether the service was asked to.
   */
  bool press();

  /**
   * @brief Serve the request to press Ctrl+Alt+Del. Call before the server starts.
   *
   * @param server Server that receives the resource.
   * @param available See is_available().
   * @param press See press().
   */
  void mount(SimpleWeb::ServerBase<nvhttp::SunshineHTTPS> &server, std::function<bool()> available = is_available, std::function<bool()> press = secure_attention::press);

#ifdef _WIN32
  /**
   * @brief Find our service and bring the policy in line with the option. Call once, when the host starts.
   */
  void start();

  /**
   * @brief Bring the policy in line with the option.
   *
   * @param wanted Whether our service needs it.
   */
  void apply_policy(bool wanted);
#endif
}  // namespace remote_ultra::secure_attention
