#pragma once

#include <QDeadlineTimer>
#include <QObject>
#include <QStringList>

#include <optional>

// The product for QML: its home page, and the host installed on this computer
class Product : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString homepage READ homepage CONSTANT)
    Q_PROPERTY(bool hostInstalled READ hostInstalled CONSTANT)

public:
    // How to start the host
    struct Host
    {
        QString program;
        QStringList arguments;
    };

    explicit Product(QObject* parent = nullptr);

    static void registerType();

    // Where our installers put the host, which only an administrator can change. macOS: see HostToggle
    // servicePath: the program that Windows runs for our service. unitPath: the file systemd uses for the host
    static std::optional<Host> findWindowsHost(const QString& servicePath, const QString& programFiles);
    static std::optional<Host> findLinuxHost(const QString& clientDir, const QString& hostPath, const QString& unitPath);

    QString homepage() const;
    bool hostInstalled() const;

    // Starts the host unless it runs, and opens its page. On macOS it first asks what to do, with one of the signals below.
    Q_INVOKABLE void openHost();

    // macOS only. Lets this computer be controlled, now and after every login, and opens the host's page
    Q_INVOKABLE void turnHostOn();
    Q_INVOKABLE void turnHostOff();
    Q_INVOKABLE void openHostApproval();

signals:
    void hostFailed();
    void hostIsOff();
    void hostIsOn();
    void hostNeedsApproval();
    void hostNotChanged();

private:
    void openPage(QDeadlineTimer deadline);

    std::optional<Host> m_Host;
    bool m_HostInstalled = false; // macOS, which has no m_Host
    bool m_OpeningHost = false;
};
