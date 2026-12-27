#pragma once

#include <QList>
#include <QString>

// File shared by the client processes of one user that stream from the same host.
QString hostFilePath(const QString& hostUuid, const QString& name);

// A lock of the system on an open file, which ends with its process. Neither a file that a crash left nor what it says
// means anything, unlike with QLockFile, which believes a process id that another process may have by now.
class FileLock
{
public:
    // temporary: the holder deletes the file in the end
    explicit FileLock(const QString& path, bool temporary = false);
    ~FileLock();
    Q_DISABLE_COPY(FileLock)

    // Doesn't wait. True if this object now holds the lock, or if locks don't work there at all. A temporary one is also
    // refused where its file can't be opened.
    bool tryLock();
    void unlock();
    bool isLocked() const;

private:
    const QString m_Path;
    const bool m_Temporary;
    qintptr m_File = -1;
    bool m_Locked = false;
};

// A lock shared by the client processes of one user that stream from the same host.
// Released when unlocked, destroyed, or when its process dies.
class HostLock
{
public:
    enum class Purpose {
        Launch, // one launch at a time: the host drops a second pending one
        Audio,  // the holder plays the sound
        Window, // one window per monitor; those of other apps hold it too, but don't exclude each other
        Opening, // for WindowOpening
        Microphone, // the holder sends its microphone
        Invitations, // not of a host: the holder is the main window, which receives the codes of links
    };

    // appId tells Window locks apart; the other purposes leave it at 0.
    HostLock(const QString& hostUuid, Purpose purpose, int appId = 0);

    // Waits up to timeoutMs, forever if negative. True if this object now holds the lock.
    // Where lock files don't work at all, every process holds every lock.
    bool tryLock(int timeoutMs = 0);
    void unlock();
    bool isLocked() const;

private:
    FileLock m_File;
};

// Takes the Window lock of a window that opens. One process at a time, so that of several that open together
// exactly one is the first.
struct WindowOpening
{
    // window: the lock to take, waiting up to timeoutMs. otherApps: the ids of the host's other apps.
    WindowOpening(const QString& hostUuid, HostLock& window, const QList<int>& otherApps, int timeoutMs);

    bool locked;
    bool first; // no other window of this host is open
};

// Decides, one audio packet at a time, whether this process plays the sound of the host.
class AudioTurn
{
public:
    static constexpr int PACKETS_PER_RETRY = 20; // 100 to 200 ms

    explicit AudioTurn(const QString& hostUuid);

    // muted: this process plays nothing for now, so another one may.
    bool shouldPlay(bool muted);

private:
    HostLock m_Lock;
    int m_PacketsToRetry = 0;
};
