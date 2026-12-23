#include "settingsimport.h"
#include "hostlock.h"
#include "settingsfile.h"

#include <QCoreApplication>
#include <QSettings>
#include <QtDebug>

#define UNFINISHED "remote-ultra-import-unfinished"

static bool isNeeded(const QSettings& ours)
{
    return ours.contains(UNFINISHED) || ours.allKeys().isEmpty();
}

void SettingsImport::copy(QSettings& stock, QSettings& ours)
{
    if (!isNeeded(ours)) {
        return;
    }

    const QStringList keys = stock.allKeys();
    if (stock.status() == QSettings::AccessError) { // Moonlight itself accepts a file with a malformed line
        qWarning() << "Unable to read the settings of Moonlight:" << stock.status();
        return;
    }

    // What an interrupted copy left. Its mark goes last: the registry deletes one value at a time
    for (const QString& key : ours.allKeys()) {
        if (key != UNFINISHED) {
            ours.remove(key);
        }
    }
    if (keys.isEmpty()) {
        ours.remove(UNFINISHED);
        return;
    }

    SettingsFile::limitToOwner(ours); // the private key is among them

    // On disk before the first value, and gone only once all of them are
    ours.setValue(UNFINISHED, true);
    ours.sync();
    for (const QString& key : keys) {
        ours.setValue(key, stock.value(key));
    }
    ours.sync();
    if (ours.status() != QSettings::NoError) {
        // Not saved, for example on a full disk, but in use: with the mark, a later save would be wiped at the next start
        qWarning() << "Unable to save the settings copied from Moonlight:" << ours.status();
    }
    else {
        qInfo() << "Copied the settings of Moonlight";
    }
    ours.remove(UNFINISHED);
    ours.sync();
}

bool SettingsImport::run(const QString& stockOrganization, const QString& stockApplication, int lockTimeoutMs)
{
    QSettings ours;
    ours.setFallbacksEnabled(false);
    if (!isNeeded(ours)) {
        return true;
    }

    // Another process may be copying right now
    HostLock lock("settings-import", HostLock::Purpose::Launch);
    if (!lock.tryLock(lockTimeoutMs)) {
        return false;
    }
    ours.sync();
    if (ours.status() != QSettings::NoError) {
        return true; // unreadable is not empty
    }

    // The default format: a portable copy finds only the stock settings in its own folder
    QSettings stock(QSettings::defaultFormat(), QSettings::UserScope, stockOrganization, stockApplication);
    stock.setFallbacksEnabled(false);

    copy(stock, ours);

    if (ours.status() != QSettings::NoError) {
        // Qt forgets what it could not save with the last object, and a new key would then take the place of the copied one.
        // shortcut: files only, the registry keeps nothing in memory; upgrade if a write to it ever fails for someone
        new QSettings(QCoreApplication::instance());
    }
    return true;
}
