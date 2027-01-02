#pragma once

#include <QObject>

// The product for QML: its home page. And where our installers put the host on this computer: see HostControl
class Product : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString homepage READ homepage CONSTANT)

public:
    explicit Product(QObject* parent = nullptr);

    static void registerType();

    // The host's folder, which only an administrator can change, or nothing.
    // servicePath: the program that Windows runs for our service
    static QString findWindowsHost(const QString& servicePath, const QString& programFiles);

    // unitPath: the file systemd uses for the host
    static bool isLinuxHost(const QString& clientDir, const QString& hostPath, const QString& unitPath);

    QString homepage() const;
};
