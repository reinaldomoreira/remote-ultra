#include "reconnect.h"

#include <Limelight.h>

#include <QDateTime>
#include <QStringList>

// The lowest that the command line accepts without a warning
#define MIN_BITRATE_KBPS 500

QString Reconnect::Attempt::encode() const
{
    return QString("%1,%2").arg(deadline).arg(notBefore);
}

std::optional<Reconnect::Attempt> Reconnect::Attempt::decode(const QString& text, qint64 now)
{
    const QStringList fields = text.split(',');
    if (fields.size() != 2) {
        return std::nullopt;
    }

    bool deadlineOk, notBeforeOk;
    const qint64 deadline = fields[0].toLongLong(&deadlineOk);
    const qint64 notBefore = fields[1].toLongLong(&notBeforeOk);
    if (!deadlineOk || !notBeforeOk) {
        return std::nullopt;
    }

    // The clock may have been set back in between
    return Attempt { qMin(deadline, now + WINDOW_MS), qMin(notBefore, now + FAILED_LAUNCH_DELAY_MS) };
}

qint64 Reconnect::Attempt::delay(qint64 now) const
{
    return qMax<qint64>(0, notBefore - now);
}

qint64 Reconnect::Attempt::seekTimeout(qint64 now) const
{
    return qMax(MIN_SEEK_MS, deadline - qMax(now, notBefore));
}

std::optional<Reconnect::Retry> Reconnect::afterTermination(const std::optional<Attempt>& current, int errorCode,
                                                            std::optional<qint64> streamedMs, int bitrateKbps, qint64 now)
{
    int newBitrateKbps = 0;
    switch (errorCode) {
    case ML_ERROR_NO_VIDEO_FRAME:
        newBitrateKbps = qMin(bitrateKbps, qMax(MIN_BITRATE_KBPS, bitrateKbps / 2));
        break;
    case ML_ERROR_NO_VIDEO_TRAFFIC:
        if (!current) {
            return std::nullopt; // the ports are probably closed, which another try doesn't change
        }
        break;
    default:
        // Socket errors are positive. The other negative ones are reasons the host gave.
        if (errorCode == ML_ERROR_GRACEFUL_TERMINATION || errorCode < -1 || (!streamedMs && !current)) {
            return std::nullopt;
        }
        break;
    }

    // Without STABLE_MS, a stream that always fails right after it starts would reopen forever
    const bool sameWindow = current && streamedMs.value_or(0) < STABLE_MS;
    const qint64 deadline = sameWindow ? current->deadline : now + WINDOW_MS;
    if (now >= deadline) {
        return std::nullopt;
    }
    return Retry { { deadline, now }, newBitrateKbps };
}

std::optional<Reconnect::Retry> Reconnect::afterFailedLaunch(const std::optional<Attempt>& current, qint64 now)
{
    if (!current || now + FAILED_LAUNCH_DELAY_MS >= current->deadline) {
        return std::nullopt;
    }
    return Retry { { current->deadline, now + FAILED_LAUNCH_DELAY_MS }, 0 };
}

bool Reconnect::mayStart(const QString& appName, bool isMonitor)
{
    return isMonitor || appName.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0;
}

const std::optional<Reconnect::Attempt>& Reconnect::currentAttempt()
{
    static const std::optional<Attempt> attempt = [] {
        const QString text = qEnvironmentVariable(ENVIRONMENT_VARIABLE);
        qunsetenv(ENVIRONMENT_VARIABLE);
        return Attempt::decode(text, QDateTime::currentMSecsSinceEpoch());
    }();
    return attempt;
}
