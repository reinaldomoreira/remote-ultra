#pragma once

class QSettings;

// Takes over the hosts, this client's key and the preferences of stock Moonlight, whose settings our earlier builds
// used too. Its files are only read. The rest is not worth copying: box art and gamepad mappings are downloaded again.
namespace SettingsImport
{
    // Once, while ours are empty. Call it before anything else reads or writes the settings.
    void run();

    // All or nothing: a copy that was interrupted starts again the next time
    void copy(QSettings& stock, QSettings& ours);
}
