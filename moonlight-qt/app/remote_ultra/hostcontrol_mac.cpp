#include <QtGlobal>

#ifdef Q_OS_DARWIN

#include "hostcontrol.h"

#include <QDir>

HostToggle::State HostControl::state()
{
    return HostToggle::state();
}

bool HostControl::isRunning()
{
    return HostToggle::isRunning();
}

bool HostControl::isStockActive()
{
    return false;
}

QString HostControl::dataDir()
{
    return QDir::homePath() + "/.config/sunshine";
}

HostControl::Result HostControl::turnOn(bool, const QByteArray&)
{
    if (HostToggle::turnOn()) {
        return Result::Done;
    }
    // Not an error: the page then shows the way to System Settings
    return HostToggle::state() == HostToggle::State::NeedsApproval ? Result::Cancelled : Result::Failed;
}

HostControl::Result HostControl::turnOff()
{
    return HostToggle::turnOff() ? Result::Done : Result::Failed;
}

HostControl::Result HostControl::allow(const QByteArray& keyHash)
{
    return writeKeyHash(dataDir(), keyHash) ? Result::Done : Result::Failed;
}

#endif
