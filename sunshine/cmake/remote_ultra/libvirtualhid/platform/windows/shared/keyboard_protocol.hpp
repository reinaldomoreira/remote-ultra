/**
 * @file cmake/remote_ultra/libvirtualhid/platform/windows/shared/keyboard_protocol.hpp
 * @brief Stands in for libvirtualhid's header of the same name, which is not under an open license. Without the
 *        library's own driver nothing reads the descriptor.
 */
#pragma once

// standard includes
#include <array>
#include <cstdint>

namespace lvh::detail::windows {
  inline constexpr std::array<std::uint8_t, 0> keyboard_report_descriptor {};
}  // namespace lvh::detail::windows
