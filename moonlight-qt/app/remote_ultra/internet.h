#pragma once

// The setting that allows contact with servers other than the user's own computers. Every such contact asks here first.
// PRIVACY.md lists them: update it when one is added.
namespace Internet
{
    bool allowed();

    // The functions of moonlight-common-c, which fail without sending anything if the setting is off
    int findExternalAddressIP4(const char* stunServer, unsigned short stunPort, unsigned int* wanAddr);
    unsigned int testClientConnectivity(const char* testServer, unsigned short referencePort, unsigned int testPortFlags);
}
