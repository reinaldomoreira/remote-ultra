#include "backend/identitymanager.h"
#include "utils.h"

#include <Limelight.h>

IdentityManager* IdentityManager::get() { return nullptr; }
QString IdentityManager::getUniqueId() { return {}; }
QSslConfiguration IdentityManager::getSslConfig() { return {}; }

const char* LiGetLaunchUrlQueryParameters() { return ""; }
int LiComputeServerIdentityFromCert(const char*, const char*, uint16_t, PSERVER_IDENTITY*) { return LI_SID_FAILED; }
void LiFreeServerIdentity(PSERVER_IDENTITY) {}

bool WMUtils::isRunningWayland() { return false; }
bool WMUtils::isGpuSlow() { return false; }
