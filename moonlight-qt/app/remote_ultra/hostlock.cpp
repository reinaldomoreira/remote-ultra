#include "hostlock.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>

#define RETRY_INTERVAL_MS 100

static QString lockPath(const QString& hostUuid, HostLock::Purpose purpose, int appId)
{
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    dir.mkpath("locks");

    // The host chooses its uuid, so it must not be able to name a path
    return dir.filePath(QString("locks/%1-%2-%3.lock").arg(
        QString::number((int)purpose), QString::number(appId),
        QString::fromLatin1(QUrl::toPercentEncoding(hostUuid))));
}

HostLock::HostLock(const QString& hostUuid, Purpose purpose, int appId)
    : m_File(lockPath(hostUuid, purpose, appId))
{
    // By default a lock held for over 30 seconds may be taken from its owner
    m_File.setStaleLockTime(0);
}

HostLock::~HostLock()
{
    unlock();
}

bool HostLock::tryLock(int timeoutMs)
{
    // QLockFile would wait up to 6 seconds between attempts
    QDeadlineTimer deadline(qMax(-1, timeoutMs));
    while (!m_Locked) {
        m_Locked = m_File.tryLock(0) || m_File.error() != QLockFile::LockFailedError;
        if (m_Locked || deadline.hasExpired()) {
            break;
        }
        QThread::msleep(RETRY_INTERVAL_MS);
    }
    return m_Locked;
}

void HostLock::unlock()
{
    m_File.unlock();
    m_Locked = false;
}

bool HostLock::isLocked() const
{
    return m_Locked;
}

AudioTurn::AudioTurn(const QString& hostUuid)
    : m_Lock(hostUuid, HostLock::Purpose::Audio)
{
}

bool AudioTurn::shouldPlay(bool muted)
{
    if (muted) {
        if (m_Lock.isLocked()) {
            m_Lock.unlock();
        }
        m_PacketsToRetry = 0;
        return false;
    }

    if (m_Lock.isLocked()) {
        return true;
    }

    if (m_PacketsToRetry > 0) {
        m_PacketsToRetry--;
        return false;
    }

    m_PacketsToRetry = PACKETS_PER_RETRY - 1;
    return m_Lock.tryLock();
}
