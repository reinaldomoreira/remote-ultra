#pragma once

// Contact with servers other than the user's own computers needs the setting contactInternet.
// PRIVACY.md lists every contact: update it when one is added.
namespace Internet
{
    bool allowed();

    // The functions of moonlight-common-c, which fail without sending anything if the setting is off
    int findExternalAddressIP4(const char* stunServer, unsigned short stunPort, unsigned int* wanAddr);
    unsigned int testClientConnectivity(const char* testServer, unsigned short referencePort, unsigned int testPortFlags);
}
