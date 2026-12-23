#pragma once

#include <QString>

class QSettings;

#ifdef Q_OS_DARWIN
#define STOCK_ORGANIZATION "moonlight-stream.com"
#else
#define STOCK_ORGANIZATION "Moonlight Game Streaming Project"
#endif

// Takes over the hosts, this client's key and the preferences of stock Moonlight, whose settings our earlier builds
// used too. Its files are only read. The rest is not worth copying: box art and gamepad mappings are downloaded again.
namespace SettingsImport
{
    // Once, while ours are empty. Call it before anything else reads or writes the settings.
    // False if another process holds up the copy: go on, and a new key would take the place of the copied one.
    bool run(const QString& stockOrganization = STOCK_ORGANIZATION, const QString& stockApplication = "Moonlight",
             int lockTimeoutMs = 10000);

    // All or nothing: a copy that was interrupted starts again the next time
    void copy(QSettings& stock, QSettings& ours);
}
