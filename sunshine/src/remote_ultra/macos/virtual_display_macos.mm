/**
 * @file src/remote_ultra/macos/virtual_display_macos.mm
 * @brief Virtual monitors on macOS.
 */
// local includes
#include "src/remote_ultra/virtual_display.h"

namespace remote_ultra::virtual_display {
  std::unique_ptr<backend_t> make_backend() {
    return nullptr;
  }
}  // namespace remote_ultra::virtual_display
