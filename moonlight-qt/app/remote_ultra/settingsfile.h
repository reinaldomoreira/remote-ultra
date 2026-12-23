#pragma once

#include <QSettings>

namespace SettingsFile
{
    // Lets only the account that owns the settings file read it: it holds this client's private key.
    // Call it before the key is written, by IdentityManager or by SettingsImport.
    void limitToOwner(const QSettings& settings);
}
