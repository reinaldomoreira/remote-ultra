/**
 * @file src/remote_ultra/tls_settings.h
 * @brief The settings of the TLS library that the host uses.
 */
#pragma once

#include <openssl/crypto.h>

namespace remote_ultra::tls_settings {
  /**
   * @brief Use only the settings built into the TLS library, not its settings file.
   *
   * Must run before anything else uses the library, which reads the file once, on first use.
   */
  inline void use_builtin() {
    // Linux keeps the settings of the system, whose library it uses
#if defined(_WIN32) || defined(__APPLE__)
    OPENSSL_init_crypto(OPENSSL_INIT_NO_LOAD_CONFIG, nullptr);
#endif
  }
}  // namespace remote_ultra::tls_settings
