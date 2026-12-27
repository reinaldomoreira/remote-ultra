#include "hostlock.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>

#include <algorithm>

#ifdef Q_OS_WIN32
#include <qt_windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define RETRY_INTERVAL_MS 100
#define OPENING_TIMEOUT_MS 5000 // longer than one process waits for its Window lock

QString hostFilePath(const QString& hostUuid, const QString& name)
{
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    dir.mkpath("locks");

    // The host chooses its uuid, so it must not be able to name a path
    return dir.filePath("locks/" + name + "-" + QString::fromLatin1(QUrl::toPercentEncoding(hostUuid)));
}

FileLock::FileLock(const QString& path, bool temporary)
    : m_Path(path),
      m_Temporary(temporary)
{
}

FileLock::~FileLock()
{
    unlock();
}

bool FileLock::tryLock()
{
    if (m_Locked) {
        return true;
    }
#ifdef Q_OS_WIN32
    // Two can't have it open to write. A virus scanner may read it meanwhile
    const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(m_Path).utf16()), GENERIC_WRITE,
                                    FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    // A temporary one can't be opened either while its holder deletes it
    if (file == INVALID_HANDLE_VALUE && (m_Temporary || GetLastError() == ERROR_SHARING_VIOLATION)) {
        return false;
    }
    m_File = qintptr(file);
#else
    const QByteArray path = QFile::encodeName(m_Path);
    const int file = open(path.constData(), O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (file == -1 && m_Temporary) {
        return false; // on a network folder, also while its holder deletes it
    }
    if (file != -1) {
        const bool held = flock(file, LOCK_EX | LOCK_NB) != 0 && (errno == EWOULDBLOCK || errno == EACCES); // EACCES: SMB
        struct stat opened, named;
        // Its holder may have deleted it after open(), and then the next process would lock another file
        if (held || fstat(file, &opened) != 0 || stat(path.constData(), &named) != 0 || opened.st_ino != named.st_ino ||
                opened.st_dev != named.st_dev) {
            close(file);
            return false;
        }
    }
    m_File = file;
#endif
    m_Locked = true;
    return true;
}

void FileLock::unlock()
{
    m_Locked = false;
    if (m_File == -1) {
        return;
    }
#ifdef Q_OS_WIN32
    CloseHandle(HANDLE(m_File));
    if (m_Temporary) {
        QFile::remove(m_Path); // fails if another process holds it by now
    }
#else
    if (m_Temporary) {
        QFile::remove(m_Path); // while no other process can hold it
    }
    flock(int(m_File), LOCK_UN); // a child that is just starting may still have the file open
    close(int(m_File));
#endif
    m_File = -1;
}

bool FileLock::isLocked() const
{
    return m_Locked;
}

HostLock::HostLock(const QString& hostUuid, Purpose purpose, int appId)
    : m_File(hostFilePath(hostUuid, QString("%1-%2").arg((int)purpose).arg(appId)))
{
}

bool HostLock::tryLock(int timeoutMs)
{
    QDeadlineTimer deadline(qMax(-1, timeoutMs));
    while (!m_File.tryLock()) {
        if (deadline.hasExpired()) {
            return false;
        }
        QThread::msleep(RETRY_INTERVAL_MS);
    }
    return true;
}

void HostLock::unlock()
{
    m_File.unlock();
}

bool HostLock::isLocked() const
{
    return m_File.isLocked();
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
