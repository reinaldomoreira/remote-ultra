#include "hostlock.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>

#include <algorithm>

#define RETRY_INTERVAL_MS 100
#define OPENING_TIMEOUT_MS 5000 // longer than one process waits for its Window lock

QString hostFilePath(const QString& hostUuid, const QString& name)
{
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    dir.mkpath("locks");

    // The host chooses its uuid, so it must not be able to name a path
    return dir.filePath("locks/" + name + "-" + QString::fromLatin1(QUrl::toPercentEncoding(hostUuid)));
}

HostLock::HostLock(const QString& hostUuid, Purpose purpose, int appId)
    : m_File(hostFilePath(hostUuid, QString("%1-%2").arg((int)purpose).arg(appId)) + ".lock")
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
#ifdef Q_OS_WIN32
        // The file of a client that crashed looks held once another client gets its process id. Windows refuses to
        // delete a file that its holder has open; Unix doesn't, and this could take the lock from a new holder there.
        m_Locked = m_Locked || (m_File.removeStaleLockFile() && m_File.tryLock(0));
#endif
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

WindowOpening::WindowOpening(const QString& hostUuid, HostLock& window, const QList<int>& otherApps, int timeoutMs)
{
    HostLock opening(hostUuid, HostLock::Purpose::Opening);
    opening.tryLock(OPENING_TIMEOUT_MS); // without it, only the record of the clipboard may be wrong

    locked = window.tryLock(timeoutMs);
    first = locked && std::none_of(otherApps.begin(), otherApps.end(), [&hostUuid](int appId) {
        return !HostLock(hostUuid, HostLock::Purpose::Window, appId).tryLock();
    });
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
