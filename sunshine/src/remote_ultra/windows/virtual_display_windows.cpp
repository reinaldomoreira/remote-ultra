/**
 * @file src/remote_ultra/windows/virtual_display_windows.cpp
 * @brief Virtual monitors on Windows.
 */
// local includes
#include "src/remote_ultra/virtual_display.h"

namespace remote_ultra::virtual_display {
  std::unique_ptr<backend_t> make_backend() {
    return nullptr;
  }
}  // namespace remote_ultra::virtual_display
