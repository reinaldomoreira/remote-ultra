#include "settingsimport.h"
#include "hostlock.h"

#include <QCoreApplication>
#include <QSettings>
#include <QtDebug>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

#define UNFINISHED "remote-ultra-import-unfinished"

#ifdef Q_OS_DARWIN
#define STOCK_ORGANIZATION "moonlight-stream.com"
#else
#define STOCK_ORGANIZATION "Moonlight Game Streaming Project"
#endif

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

void SettingsImport::run()
{
    QSettings ours;
    ours.setFallbacksEnabled(false);
    if (!isNeeded(ours)) {
        return;
    }

    // Another process may be copying right now
    HostLock lock("settings-import", HostLock::Purpose::Launch);
    lock.tryLock(-1);
    ours.sync();
    if (ours.status() != QSettings::NoError) {
        return; // unreadable is not empty
    }

    // The default format: a portable copy finds only the stock settings in its own folder
    QSettings stock(QSettings::defaultFormat(), QSettings::UserScope, STOCK_ORGANIZATION, "Moonlight");
    stock.setFallbacksEnabled(false);

#ifdef Q_OS_UNIX
    // The settings hold the private key, and Qt would let everyone read a new file
    const mode_t mask = umask(077);
    copy(stock, ours);
    umask(mask);
#else
    copy(stock, ours);
#endif

    if (ours.status() != QSettings::NoError) {
        // Qt forgets what it could not save with the last object, and a new key would then take the place of the copied one.
        // shortcut: files only, the registry keeps nothing in memory; upgrade if a write to it ever fails for someone
        new QSettings(QCoreApplication::instance());
    }
}
