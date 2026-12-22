/**
 * @file src/remote_ultra/linux/virtual_display_kwin.cpp
 * @brief Virtual monitors on KDE Plasma.
 */
// local includes
#include "src/remote_ultra/virtual_display.h"

namespace remote_ultra::virtual_display {
  std::unique_ptr<backend_t> make_backend() {
    return nullptr;
  }
}  // namespace remote_ultra::virtual_display
