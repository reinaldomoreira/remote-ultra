/**
 * @file cmake/remote_ultra/libvirtualhid/windows_broker_client.cpp
 * @brief Stands in for libvirtualhid's file of the same name: there is never a broker, so the library types and moves
 *        the mouse through Windows' own SendInput.
 */

// local includes
#include "platform/windows/windows_broker_client.hpp"

namespace lvh::detail::windows_broker {
  LvhWindowsBrokerRequestHeader make_request_header(LvhWindowsBrokerRequestType, std::uint32_t) {
    return {};
  }

  OperationStatus response_status(std::uint32_t, std::string_view) {
    return OperationStatus::failure(ErrorCode::backend_unavailable, "Not part of this build");
  }

  OperationStatus call_bytes(std::span<const std::byte>, std::span<std::byte>, std::string_view) {
    return response_status(0, {});
  }
}  // namespace lvh::detail::windows_broker
