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

HostControl::Status HostControl::status()
{
    const QString app = QCoreApplication::applicationDirPath();
    if (!app.startsWith("/opt/")) { // spares everyone else the call
        return {};
    }
    const auto output = systemctl({ "show", "-p", "UnitFileState,ActiveState,FragmentPath", HOST_UNIT });
    const Unit unit = parseUnit(output.value_or(QByteArray()));
    // Our package has to have brought both this app and the host
    if (!Product::isLinuxHost(app, "/usr/bin/sunshine", unit.path)) {
        return {};
    }
    return { unit.enabled ? HostToggle::State::On : HostToggle::State::Off, unit.active };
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
