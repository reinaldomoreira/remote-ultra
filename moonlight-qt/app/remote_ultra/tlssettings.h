#pragma once

#include <QtGlobal>

#include <openssl/crypto.h>

namespace TlsSettings
{
    // Use only the settings built into OpenSSL, not its settings file. Must run before anything else uses the library,
    // which reads the file once, on first use. Qt uses the same copy of it.
    inline void useBuiltin()
    {
        // On Linux our AppImage has an OpenSSL that reads no file, and other packages keep the settings of the system
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN)
        OPENSSL_init_crypto(OPENSSL_INIT_NO_LOAD_CONFIG, nullptr);
#endif
    }
}
