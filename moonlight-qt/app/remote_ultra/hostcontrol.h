#pragma once

#include "hosttoggle.h"

#include <QByteArray>
#include <QString>

// Turns control of this computer on and off: the host that our installer put beside this app.
// Everything here may take long, so call it on a thread of its own.
namespace HostControl
{
    enum class Result
    {
        Done,
        Failed,
        NotRestored,   // failed, and what was changed until then could not be undone
        NotCopied,     // failed: the settings of stock Sunshine could not be copied. Nothing was changed
        Cancelled,     // by the person, who needs no error
        StockInTheWay, // stock Sunshine is on this computer and uses the same ports. Nothing was changed
    };

    struct Status
    {
        HostToggle::State state = HostToggle::State::Unavailable;
        bool running = false; // however it was started
    };
    Status status();

    // Stock Sunshine runs or can start by itself. Always false outside Windows
    bool isStockActive();

    // Where the host keeps its files. Empty without a host
    QString dataDir();

    // keyHash: see HostLink. Only Windows uses it here, to ask for an administrator once and not twice
    Result turnOn(bool replaceStock, const QByteArray& keyHash);
    Result turnOff();

    // Lets this app manage the host, until the next one asks
    Result allow(const QByteArray& keyHash);

    // For macOS and Linux, where the host's files belong to the user
    bool writeKeyHash(const QString& dataDir, const QByteArray& keyHash);

    // What the exit code of the helper on Windows means: tools/remote_ultra_host.h of the host
    Result helperResult(unsigned long code);

    // What `systemctl show` says about the host
    struct Unit
    {
        QString path;
        bool enabled = false;
        bool active = false;
    };
    Unit parseUnit(const QByteArray& output);
}
