#include "reconnect.h"

#ifdef Q_OS_WIN32
#include <winsock2.h>
#else
#include <errno.h>
#endif

#include <Limelight.h>

#include "SDL_compat.h"

#include <QDateTime>
#include <QNetworkProxy>
#include <QStringList>
#include <QUdpSocket>

#include <algorithm>

// The lowest that the command line accepts without a warning
#define MIN_BITRATE_KBPS 500

QString Reconnect::Attempt::encode() const
{
    return QString("%1,%2,%3,%4").arg(deadline).arg(notBefore).arg(fullBitrateKbps).arg((int)hostSignedOut);
}

std::optional<Reconnect::Attempt> Reconnect::Attempt::decode(const QString& text, qint64 now)
{
    const QStringList fields = text.split(',');
    if (fields.size() != 4) {
        return std::nullopt;
    }

    bool deadlineOk, notBeforeOk, bitrateOk;
    const qint64 deadline = fields[0].toLongLong(&deadlineOk);
    const qint64 notBefore = fields[1].toLongLong(&notBeforeOk);
    const int fullBitrateKbps = fields[2].toInt(&bitrateOk);
    if (!deadlineOk || !notBeforeOk || !bitrateOk) {
        return std::nullopt;
    }

    // The clock may have been set back in between
    return Attempt { qMin(deadline, now + WINDOW_MS), qMin(notBefore, now + FAILED_LAUNCH_DELAY_MS), fullBitrateKbps,
                     fields[3] == QLatin1String("1") };
}

qint64 Reconnect::Attempt::delay(qint64 now) const
{
    return qMax<qint64>(0, notBefore - now);
}

qint64 Reconnect::Attempt::seekTimeout(qint64 now) const
{
    return qMax(MIN_SEEK_MS, deadline - qMax(now, notBefore));
}

int Reconnect::Attempt::timeLeft(qint64 now) const
{
    return (int)qBound(MIN_SEEK_MS, deadline - now, WINDOW_MS);
}

static bool isNetworkDown(int errorCode)
{
    switch (errorCode) {
#ifdef Q_OS_WIN32
    case WSAENETDOWN:
    case WSAENETUNREACH:
    case WSAENETRESET:
    case WSAEHOSTDOWN:
    case WSAEHOSTUNREACH:
    case WSAEADDRNOTAVAIL:
#else
    case ENETDOWN:
    case ENETUNREACH:
    case ENETRESET:
    case EHOSTDOWN:
    case EHOSTUNREACH:
    case EADDRNOTAVAIL:
    case EPERM: // a local firewall
#endif
        return true;
    default:
        return false;
    }
}

bool Reconnect::canReopen(bool desktopEnvironment, bool startedFromGui)
{
    return desktopEnvironment || !startedFromGui;
}

quint32 Reconnect::silentMs(const QList<quint32>& signsOfLife, quint32 now)
{
    std::optional<quint32> silent;
    for (quint32 sign : signsOfLife) {
        if (sign != 0) {
            silent = qMin(silent.value_or(now - sign), now - sign); // right also after the ticks wrap
        }
    }
    return silent.value_or(0);
}

bool Reconnect::endedByHost(int errorCode, quint32 silentMs, bool canSend)
{
    // The other positive codes don't tell: a refused packet follows the host's goodbye on Linux, and old
    // versions of GFE give their own reasons as positive numbers.
    return canSend && errorCode >= -1 && silentMs < OUTAGE_MS && !isNetworkDown(errorCode);
}

bool Reconnect::canSend(const QHostAddress& host, quint16 port)
{
    QUdpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    return socket.writeDatagram(QByteArray(1, '\0'), host, port) != -1;
}

std::optional<Reconnect::Retry> Reconnect::afterTermination(const std::optional<Attempt>& current, int errorCode,
                                                            std::optional<qint64> streamedMs, int bitrateKbps, qint64 now)
{
    const bool stable = streamedMs.value_or(0) >= STABLE_MS;
    int fullBitrateKbps = current ? current->fullBitrateKbps : 0;
    int newBitrateKbps = 0;
    if (stable) {
        newBitrateKbps = fullBitrateKbps;
        fullBitrateKbps = 0;
    }

    switch (errorCode) {
    case ML_ERROR_NO_VIDEO_FRAME:
        newBitrateKbps = qMin(bitrateKbps, qMax(MIN_BITRATE_KBPS, bitrateKbps / 2));
        if (fullBitrateKbps == 0 && newBitrateKbps < bitrateKbps) {
            fullBitrateKbps = bitrateKbps;
        }
        break;
    case ML_ERROR_NO_VIDEO_TRAFFIC:
        if (!current) {
            return std::nullopt; // the ports are probably closed, which another try doesn't change
        }
        break;
    case HOST_ASKS_TO_REOPEN:
    case HOST_SIGNED_OUT:
        break;
    default:
        // Below -1 are the reasons that the host gave
        if (errorCode == ML_ERROR_GRACEFUL_TERMINATION || errorCode < -1 || (!streamedMs && !current)) {
            return std::nullopt;
        }
        break;
    }

    // Without STABLE_MS, a stream that always fails right after it starts would reopen forever
    const bool sameWindow = current && !stable;
    const qint64 deadline = sameWindow ? current->deadline : now + WINDOW_MS;
    if (now >= deadline) {
        return std::nullopt;
    }
    const bool signedOut = errorCode == HOST_SIGNED_OUT;
    return Retry { { deadline, signedOut ? now + SIGN_OUT_DELAY_MS : now, fullBitrateKbps, signedOut }, newBitrateKbps };
}

std::optional<Reconnect::Retry> Reconnect::afterFailedLaunch(const std::optional<Attempt>& current, qint64 now)
{
    if (!current || now + FAILED_LAUNCH_DELAY_MS >= current->deadline) {
        return std::nullopt;
    }
    return Retry { { current->deadline, now + FAILED_LAUNCH_DELAY_MS, current->fullBitrateKbps,
                     current->hostSignedOut }, 0 };
}

bool Reconnect::mayStart(const QString& appName, bool isMonitor)
{
    return isMonitor || appName.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0;
}

bool Reconnect::isAddressGone(const QHostAddress& address, const QList<QHostAddress>& current)
{
    return std::none_of(current.begin(), current.end(), [&address](const QHostAddress& other) {
        return other.isEqual(address);
    });
}

bool Reconnect::isUserInputPending()
{
    SDL_PumpEvents();
    return SDL_HasEvent(SDL_QUIT) || SDL_HasEvent(SDL_KEYDOWN) || SDL_HasEvent(SDL_CONTROLLERBUTTONDOWN);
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
