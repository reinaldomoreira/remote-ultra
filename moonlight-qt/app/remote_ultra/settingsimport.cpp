#include "settingsimport.h"
#include "hostlock.h"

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
    if (stock.status() != QSettings::NoError) {
        qWarning() << "Unable to read the settings of Moonlight:" << stock.status();
        return;
    }

    ours.clear();
    if (keys.isEmpty()) {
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
        qWarning() << "Unable to copy the settings of Moonlight:" << ours.status();
        return;
    }
    ours.remove(UNFINISHED);
    ours.sync();
    qInfo() << "Copied the settings of Moonlight";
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
}
