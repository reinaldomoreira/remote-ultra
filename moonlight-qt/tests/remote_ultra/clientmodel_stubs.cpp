#include "backend/identitymanager.h"
#include "utils.h"

#include <Limelight.h>

IdentityManager* IdentityManager::get() { return nullptr; }
QString IdentityManager::getUniqueId() { return {}; }
QSslConfiguration IdentityManager::getSslConfig() { return {}; }

const char* LiGetLaunchUrlQueryParameters() { return ""; }

bool WMUtils::isRunningWayland() { return false; }
bool WMUtils::isGpuSlow() { return false; }
