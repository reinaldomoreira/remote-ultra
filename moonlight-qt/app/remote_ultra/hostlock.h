#pragma once

#include <QLockFile>
#include <QString>

// File shared by the client processes of one user that stream from the same host.
QString hostFilePath(const QString& hostUuid, const QString& name);

// A lock shared by the client processes of one user that stream from the same host.
// Released when unlocked, destroyed, or when its process dies.
class HostLock
{
public:
    enum class Purpose {
        Launch, // one launch at a time: the host drops a second pending one
        Audio,  // the holder plays the sound
        Window, // one window per monitor
    };

    // appId tells Window locks apart; the other purposes leave it at 0.
    HostLock(const QString& hostUuid, Purpose purpose, int appId = 0);
    ~HostLock();
    Q_DISABLE_COPY(HostLock)

    // Waits up to timeoutMs, forever if negative. True if this object now holds the lock.
    // Where lock files don't work at all, every process holds every lock.
    bool tryLock(int timeoutMs = 0);
    void unlock();
    bool isLocked() const;

private:
    QLockFile m_File;
    bool m_Locked = false;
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
