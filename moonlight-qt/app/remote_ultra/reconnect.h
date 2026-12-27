#pragma once

#include <QHostAddress>
#include <QList>
#include <QString>

#include <optional>

// Decides whether a stream that failed opens again, in a new process. Times are in ms since the epoch,
// because the process that lost the stream and the one that reopens it must agree on them.
namespace Reconnect
{
    // Names the variable that carries an Attempt to the new process
    constexpr const char* ENVIRONMENT_VARIABLE = "REMOTE_ULTRA_RECONNECT";

    constexpr qint64 WINDOW_MS = 120000; // how long to keep trying
    constexpr qint64 STABLE_MS = 30000; // a stream that lasted this long earns a new window
    constexpr qint64 FAILED_LAUNCH_DELAY_MS = 10000; // the host drops a launch that nobody used after this long
    constexpr qint64 MIN_SEEK_MS = 5000;
    constexpr quint32 NO_VIDEO_AFTER_MS = 2000;
    constexpr quint32 OUTAGE_MS = 8000; // common-c takes 10 s without an answer to notice that the network is gone

    // The host's reason to end a stream that must connect again. Same as REOPEN_REASON in sunshine/src/stream.cpp.
    constexpr int HOST_ASKS_TO_REOPEN = (int)0xA0520001;
    // The same because the person signed out. Same as in sunshine/src/remote_ultra/sign_out.h.
    constexpr int HOST_SIGNED_OUT = (int)0xA0520002;
    constexpr qint64 SIGN_OUT_DELAY_MS = 3000; // the host's service waits this long before it starts the host again

    // A process that exists to bring back a lost stream
    struct Attempt
    {
        qint64 deadline;
        qint64 notBefore;
        int fullBitrateKbps = 0; // what the user chose, if this process uses less. 0: not lowered
        bool hostSignedOut = false; // why the stream was lost

        QString encode() const;
        static std::optional<Attempt> decode(const QString& text, qint64 now);

        qint64 delay(qint64 now) const;
        qint64 seekTimeout(qint64 now) const; // counted from the end of the delay
        int timeLeft(qint64 now) const;
    };

    struct Retry
    {
        Attempt attempt;
        int bitrateKbps; // 0: unchanged
    };

    // Whether a new process can take over the stream. Without a desktop environment one process owns the
    // display, and a client started from its GUI goes back to it instead of ending.
    bool canReopen(bool desktopEnvironment, bool startedFromGui);

    // Time since the latest sign of life. Ticks of 0 stand for a sign that never came; 0 if none did.
    quint32 silentMs(const QList<quint32>& signsOfLife, quint32 now);

    // Whether the host, or another device through it, closed a connection that worked. The host may just
    // disconnect, which common-c reports like a lost network.
    // silentMs: since the last video or audio, or since the connection if there was none. A host without a
    // picture to send, for example with its monitor off, may still send audio.
    // canSend: see below. common-c often reports a failure to send as it does a disconnect.
    bool endedByHost(int errorCode, quint32 silentMs, bool canSend);

    // Whether packets to the host leave this computer, which a local firewall may prevent. Sends one, which the host ignores.
    // Not exact: a rule may be gone by now, or spare a stream that was already running.
    bool canSend(const QHostAddress& host, quint16 port);

    // current: the attempt this process is, if any.
    // errorCode: what common-c passed to connectionTerminated.
    // streamedMs: from the first to the last frame, empty if there was none.
    std::optional<Retry> afterTermination(const std::optional<Attempt>& current, int errorCode,
                                          std::optional<qint64> streamedMs, int bitrateKbps, qint64 now);

    // The connection could not be established. Only an attempt tries again: the user is waiting for the
    // result of a launch of their own.
    std::optional<Retry> afterFailedLaunch(const std::optional<Attempt>& current, qint64 now);

    // Whether to start again an app that ended while the connection was lost
    bool mayStart(const QString& appName, bool isMonitor);

    // Whether the address this computer reached the host from is gone. Without it a connection can't recover.
    bool isAddressGone(const QHostAddress& address, const QList<QHostAddress>& current);

    // Whether SDL's queue holds what may be a request to quit
    bool isUserInputPending();

    // The attempt this process is. Not inherited by the processes it starts.
    const std::optional<Attempt>& currentAttempt();
}
