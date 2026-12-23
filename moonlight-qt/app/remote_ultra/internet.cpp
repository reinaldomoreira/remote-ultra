#include "internet.h"
#include "settings/streamingpreferences.h"

#include <Limelight.h>

bool Internet::allowed()
{
    return StreamingPreferences::get()->contactInternet;
}

int Internet::findExternalAddressIP4(const char* stunServer, unsigned short stunPort, unsigned int* wanAddr)
{
    return allowed() ? LiFindExternalAddressIP4(stunServer, stunPort, wanAddr) : -1;
}

unsigned int Internet::testClientConnectivity(const char* testServer, unsigned short referencePort, unsigned int testPortFlags)
{
    return allowed() ? LiTestClientConnectivity(testServer, referencePort, testPortFlags) : ML_TEST_RESULT_INCONCLUSIVE;
}
