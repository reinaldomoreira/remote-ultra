#pragma once

#include <QSettings>

class NvApp
{
public:
    NvApp() {}
    explicit NvApp(QSettings& settings);

    bool operator==(const NvApp& other) const
    {
        return id == other.id &&
                name == other.name &&
                hdrSupported == other.hdrSupported &&
                isAppCollectorGame == other.isAppCollectorGame &&
                hidden == other.hidden &&
                directLaunch == other.directLaunch &&
                isMonitor == other.isMonitor &&
                isVirtualMonitor == other.isVirtualMonitor;
    }

    bool operator!=(const NvApp& other) const
    {
        return !operator==(other);
    }

    bool isInitialized()
    {
        // We use isNull() instead of isEmpty() here because we want
        // to detect cases where the name is unassigned, not empty.
        return id != 0 && !name.isNull();
    }

    // A monitor is found by its id too: its name changes with the arrangement of the host's screens.
    bool isMonitorWithId(const QString& text) const
    {
        return isMonitor && QString::number(id) == text;
    }

    void
    serialize(QSettings& settings) const;

    int id = 0;
    QString name;
    bool hdrSupported = false;
    bool isAppCollectorGame = false;
    bool hidden = false;
    bool directLaunch = false;
    bool isMonitor = false;
    bool isVirtualMonitor = false; // opening it creates the monitor on the host; isMonitor is set too
};

Q_DECLARE_METATYPE(NvApp)
