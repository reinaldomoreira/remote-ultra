#include "backend/identitymanager.h"
#include "settings/compatfetcher.h"
#include "utils.h"

#include <Limelight.h>

IdentityManager* IdentityManager::get() { return nullptr; }
QString IdentityManager::getUniqueId() { return {}; }
QSslConfiguration IdentityManager::getSslConfig() { return QSslConfiguration::defaultConfiguration(); }

bool CompatFetcher::isGfeVersionSupported(QString) { return true; }

const char* LiGetLaunchUrlQueryParameters() { return ""; }

// As the library does for a self-signed certificate: the identity is its public key
int LiComputeServerIdentityFromCert(const char* pem, const char*, uint16_t, PSERVER_IDENTITY* identity)
{
    const QByteArray key = QSslCertificate(QByteArray(pem)).publicKey().toDer();
    *identity = new SERVER_IDENTITY { qstrdup(key.toHex().constData()), nullptr };
    return LI_SID_OK;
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
