/**
 * @file src/remote_ultra/share_handle_lock.h
 * @brief Keeps the capture from sharing a texture while AMD's encoder library has patched that system call.
 */
#pragma once

// standard includes
#include <mutex>

namespace remote_ultra {
  /**
   * @brief Hold it to open an AMF encoder and to call CreateSharedHandle().
   *
   * While AMF opens an encoder, it detours D3DKMTShareObjects() for the whole process a few times, for a fraction of a
   * millisecond, and keeps the address of the original where only its own thread finds it. Any other thread that
   * shares a texture meanwhile calls address 0, which ends the host.
   */
  inline std::mutex share_handle_mutex;
}  // namespace remote_ultra
