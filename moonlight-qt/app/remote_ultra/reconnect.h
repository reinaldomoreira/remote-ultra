#pragma once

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
    constexpr quint32 LOST_AFTER_MS = 2000; // without frames

    // A process that exists to bring back a lost stream
    struct Attempt
    {
        qint64 deadline;
        qint64 notBefore;

        QString encode() const;
        static std::optional<Attempt> decode(const QString& text, qint64 now);

        qint64 delay(qint64 now) const;
        qint64 seekTimeout(qint64 now) const; // counted from the end of the delay
    };

    struct Retry
    {
        Attempt attempt;
        int bitrateKbps; // 0: unchanged
    };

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

    // The attempt this process is. Not inherited by the processes it starts.
    const std::optional<Attempt>& currentAttempt();
}
