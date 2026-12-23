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
    Q_PROPERTY(bool openingHost READ openingHost NOTIFY openingHostChanged)

public:
    // How to start the host
    struct Host
    {
        QString program;
        QStringList arguments;
    };

    explicit Product(QObject* parent = nullptr);

    static void registerType();

    // Where our installers put the host, which only an administrator can change (on macOS, inside this app).
    // servicePath: the program that Windows runs for our service
    static std::optional<Host> findWindowsHost(const QString& servicePath, const QString& programFiles);
    static std::optional<Host> findMacHost(const QString& clientDir);
    static std::optional<Host> findLinuxHost(const QString& clientDir, const QString& hostPath);

    QString homepage() const;
    bool hostInstalled() const;
    bool openingHost() const;

    // Starts the host unless it runs, and opens its page
    Q_INVOKABLE void openHost();

signals:
    void openingHostChanged();
    void hostFailed();

private:
    void setOpeningHost(bool opening);
    void openPage(QDeadlineTimer deadline);

    std::optional<Host> m_Host;
    bool m_OpeningHost = false;
};
