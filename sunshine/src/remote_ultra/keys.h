/**
 * @file src/remote_ultra/keys.h
 * @brief Keys that libvirtualhid does not type on some hosts, such as those only ABNT2 keyboards have.
 */
#pragma once

// standard includes
#include <cstdint>
#include <optional>
#include <string_view>

namespace remote_ultra::keys {
  /**
   * @brief Operating system of the host, as named in the `RemoteUltraPlatform` element of serverinfo.
   */
  constexpr std::string_view platform =
#ifdef _WIN32
    "windows";
#elif defined(__APPLE__)
    "macos";
#else
    "linux";
#endif

  /**
   * @brief How to type one key.
   */
  struct route_t {
    std::uint16_t key_code;  ///< Virtual key for libvirtualhid.
    std::optional<std::uint16_t> macos_key;  ///< macOS key code to post directly instead.

    bool operator==(const route_t &) const = default;
  };

  /**
   * @brief Choose how to type a key.
   *
   * @param host Host operating system, one of the values of `platform`.
   * @param key_code Windows virtual key sent by the client.
   * @return Route for the key; most keys are left as they are.
   */
  route_t route(std::string_view host, std::uint16_t key_code);

  /**
   * @brief Follow the modifiers held on a macOS host.
   *
   * @param flags CGEventFlags before the event.
   * @param key_code Windows virtual key of the event.
   * @param release Whether the key goes up.
   * @return CGEventFlags after the event, unchanged for other keys.
   */
  std::uint64_t macos_modifiers(std::uint64_t flags, std::uint16_t key_code, bool release);

  /**
   * @brief Type a key that libvirtualhid would drop. Must see every key event, in order.
   *
   * @param key_code Windows virtual key; replaced when libvirtualhid must type another one.
   * @param release Whether the key goes up.
   * @return True when the key was typed here and must not reach libvirtualhid.
   */
  bool handle(std::uint16_t &key_code, bool release);

#ifdef __APPLE__
  /**
   * @brief Post a key event to the login session.
   *
   * @param macos_key macOS key code.
   * @param release Whether the key goes up.
   * @param modifiers CGEventFlags of the held modifiers.
   */
  void post(std::uint16_t macos_key, bool release, std::uint64_t modifiers);
#endif
}  // namespace remote_ultra::keys
