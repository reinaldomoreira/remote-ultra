#include <QtGlobal>

#if defined(Q_OS_UNIX) && !defined(Q_OS_DARWIN)

#include "hostcontrol.h"
#include "product.h"

#include <QCoreApplication>
#include <QProcess>
#include <QStandardPaths>

#include <optional>

#define HOST_UNIT "app-dev.lizardbyte.app.Sunshine.service"
// The host needs up to 10 seconds to end its streams
#define SYSTEMCTL_TIMEOUT_MS 60000

// What it printed, or nothing if it failed
static std::optional<QByteArray> systemctl(const QStringList& arguments)
{
    QProcess process;
    process.start("/usr/bin/systemctl", QStringList("--user") + arguments);
    if (!process.waitForFinished(SYSTEMCTL_TIMEOUT_MS) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        return std::nullopt;
    }
    return process.readAllStandardOutput();
}

// Nothing unless our package brought both this app and the host
static std::optional<HostControl::Unit> hostUnit()
{
    const QString app = QCoreApplication::applicationDirPath();
    if (!app.startsWith("/opt/")) { // spares everyone else the call
        return std::nullopt;
    }
    const auto output = systemctl({ "show", "-p", "UnitFileState,ActiveState,FragmentPath", HOST_UNIT });
    const HostControl::Unit unit = HostControl::parseUnit(output.value_or(QByteArray()));
    return Product::isLinuxHost(app, "/usr/bin/sunshine", unit.path) ? std::optional(unit) : std::nullopt;
}

HostToggle::State HostControl::state()
{
    const auto unit = hostUnit();
    return !unit ? HostToggle::State::Unavailable : unit->enabled ? HostToggle::State::On : HostToggle::State::Off;
}

bool HostControl::isRunning()
{
    const auto unit = hostUnit();
    return unit && unit->active;
}

bool HostControl::isStockActive()
{
    return false;
}

QString HostControl::dataDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/sunshine";
}

HostControl::Result HostControl::turnOn(bool, const QByteArray&)
{
    return systemctl({ "enable", "--now", HOST_UNIT }) ? Result::Done : Result::Failed;
}

HostControl::Result HostControl::turnOff()
{
    return systemctl({ "disable", "--now", HOST_UNIT }) ? Result::Done : Result::Failed;
}

HostControl::Result HostControl::allow(const QByteArray& keyHash)
{
    return writeKeyHash(dataDir(), keyHash) ? Result::Done : Result::Failed;
}

#endif
