#include "hostcontrol.h"

#include <QDir>
#include <QFile>
#include <QList>
#include <QSaveFile>

// The parts that the tests of every system can reach

bool HostControl::writeKeyHash(const QString& dataDir, const QByteArray& keyHash)
{
    const QString folder = dataDir + "/credentials";
    if (dataDir.isEmpty() || !QDir().mkpath(folder) ||
            !QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
        return false;
    }
    QSaveFile file(folder + "/app_key");
    return file.open(QIODevice::WriteOnly) && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
            file.write(keyHash) == keyHash.size() && file.commit();
}

HostControl::Result HostControl::helperResult(unsigned long code)
{
    switch (code) {
    case 0:
        return Result::Done;
    case 3:
        return Result::StockInTheWay;
    case 4:
        return Result::NotRestored;
    case 5:
        return Result::NotCopied;
    default: // also 2: wrong arguments, or our service is not registered
        return Result::Failed;
    }
}

HostControl::Unit HostControl::parseUnit(const QByteArray& output)
{
    Unit unit;
    for (const QByteArray& line : output.split('\n')) {
        const QByteArray value = line.mid(line.indexOf('=') + 1).trimmed();
        if (line.startsWith("FragmentPath=")) {
            unit.path = QString::fromLocal8Bit(value);
        }
        else if (line.startsWith("UnitFileState=")) {
            unit.enabled = value == "enabled";
        }
        else if (line.startsWith("ActiveState=")) {
            unit.active = value == "active";
        }
    }
    return unit;
}
