/**
 * @file cmake/remote_ultra/libvirtualhid/macos_broker_client.cpp
 * @brief Stands in for libvirtualhid's file of the same name: there is never a broker, so no gamepads. The library
 *        types and moves the mouse through macOS' own events (CGEvent), which never used the broker.
 */

// local includes
#include "platform/macos/macos_broker_client.hpp"

namespace lvh::detail {
  BackendGamepadCreationResult create_macos_brokered_gamepad(DeviceId, const CreateGamepadOptions &) {
    return {OperationStatus::failure(ErrorCode::backend_unavailable, "Not part of this build"), nullptr};
  }
}  // namespace lvh::detail
