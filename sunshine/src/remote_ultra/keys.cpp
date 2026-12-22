/**
 * @file src/remote_ultra/keys.cpp
 * @brief Keys that libvirtualhid does not type on some hosts, such as those only ABNT2 keyboards have.
 */
// local includes
#include "keys.h"

namespace remote_ultra::keys {
  namespace {
    constexpr std::uint16_t VK_PERIOD = 0xBE;
    constexpr std::uint16_t VK_ABNT_SLASH = 0xC1;  // "/ ?" on ABNT2, "\ _" on JIS
    constexpr std::uint16_t VK_ABNT_SEPARATOR = 0xC2;  // numpad "." on ABNT2
    constexpr std::uint16_t VK_102ND = 0xE2;  // "\ |" on ABNT2, next to the left Shift
  }  // namespace

  route_t route(std::string_view host, std::uint16_t key_code) {
    if (host == "linux" && key_code == VK_ABNT_SEPARATOR) {
      return {VK_PERIOD, std::nullopt};
    }
    if (host == "macos") {
      switch (key_code) {
        case VK_ABNT_SLASH:
          return {key_code, 0x5E};  // kVK_JIS_Underscore
        case VK_ABNT_SEPARATOR:
          return {key_code, 0x5F};  // kVK_JIS_KeypadComma
        case VK_102ND:
          return {key_code, 0x0A};  // kVK_ISO_Section
        default:
          break;
      }
    }
    return {key_code, std::nullopt};
  }

  std::uint64_t macos_modifiers(std::uint64_t flags, std::uint16_t key_code, bool release) {
    // kCGEventFlagMask* and NX_DEVICE*KEYMASK
    constexpr std::uint64_t shift = 0x20000;
    constexpr std::uint64_t control = 0x40000;
    constexpr std::uint64_t option = 0x80000;
    constexpr std::uint64_t command = 0x100000;

    std::uint64_t generic;
    std::uint64_t left;
    std::uint64_t right;
    bool is_right = false;
    switch (key_code) {
      case 0xA1:  // right Shift
        is_right = true;
        [[fallthrough]];
      case 0x10:  // Shift, for a modifier the client holds but never pressed
      case 0xA0:  // left Shift
        generic = shift;
        left = 0x2;
        right = 0x4;
        break;
      case 0xA3:  // right Ctrl
        is_right = true;
        [[fallthrough]];
      case 0x11:  // Ctrl
      case 0xA2:  // left Ctrl
        generic = control;
        left = 0x1;
        right = 0x2000;
        break;
      case 0xA5:  // right Alt
        is_right = true;
        [[fallthrough]];
      case 0x12:  // Alt
      case 0xA4:  // left Alt
        generic = option;
        left = 0x20;
        right = 0x40;
        break;
      case 0x5C:  // right Windows
      case 0x5D:  // Menu, which libvirtualhid types as the right Command
        is_right = true;
        [[fallthrough]];
      case 0x5B:  // left Windows
        generic = command;
        left = 0x8;
        right = 0x10;
        break;
      default:
        return flags;
    }

    const auto device = is_right ? right : left;
    if (!release) {
      return flags | generic | device;
    }
    flags &= ~device;
    return (flags & (left | right)) ? flags : flags & ~generic;
  }

  bool handle(std::uint16_t &key_code, bool release) {
    const auto [key, macos_key] = route(platform, key_code);
    key_code = key;
#ifdef __APPLE__
    // Input events are delivered one at a time by the task pool
    static std::uint64_t modifiers = 0;
    modifiers = macos_modifiers(modifiers, key_code, release);
    if (macos_key) {
      post(*macos_key, release, modifiers);
      return true;
    }
#endif
    return false;
  }
}  // namespace remote_ultra::keys
