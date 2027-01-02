#include "backend/identitymanager.h"
#include "settings/compatfetcher.h"
#include "utils.h"

#include <Limelight.h>

IdentityManager* IdentityManager::get() { return nullptr; }
QString IdentityManager::getUniqueId() { return {}; }
QSslConfiguration IdentityManager::getSslConfig() { return QSslConfiguration::defaultConfiguration(); }

bool CompatFetcher::isGfeVersionSupported(QString) { return true; }

const char* LiGetLaunchUrlQueryParameters() { return ""; }

// As the library does: the identity of a self-signed certificate is its public key, and one from an authority is told apart
int LiComputeServerIdentityFromCert(const char* pem, const char*, uint16_t, PSERVER_IDENTITY* identity)
{
    const QSslCertificate certificate { QByteArray(pem) };
    const QByteArray key = certificate.publicKey().toDer();
    *identity = new SERVER_IDENTITY { qstrdup(key.toHex().constData()), nullptr };
    return certificate.isSelfSigned() ? LI_SID_OK : LI_SID_VERIFY_TRUST;
}

void LiFreeServerIdentity(PSERVER_IDENTITY identity)
{
    if (identity != nullptr) {
        delete[] identity->serverId;
        delete identity;
    }
}

bool WMUtils::isRunningWayland() { return false; }
bool WMUtils::isGpuSlow() { return false; }
