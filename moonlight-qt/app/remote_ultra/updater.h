#pragma once

#include "updatefeed.h"

#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QTemporaryDir>

#include <functional>
#include <memory>

class QNetworkReply;

// Offers and installs newer versions of the program that our Windows installer (x64) put here.
// packaging/updates.json says where the feed is and who may sign it: without a key there, this does nothing.
class Updater : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(QString version READ version NOTIFY found)
    Q_PROPERTY(int percent READ percent NOTIFY percentChanged)

public:
    struct Config
    {
        QString homepage;
        QString feed; // below the home page
        QList<QByteArray> keys;
        QString version;
        QUrl host; // of the host on this computer
        std::function<bool(const QString& path, const Update& update)> start;

        static Config ours();
    };

    explicit Updater(const Config& config = Config::ours(), QObject* parent = nullptr);

    static void registerType();

    bool available() const;
    QString version() const;
    int percent() const;

    // Looks for a newer version if the user allows it, the last look was a day ago and nobody controls this computer
    Q_INVOKABLE void check();
    // Downloads the version found and starts its installer
    Q_INVOKABLE void install();
    Q_INVOKABLE void cancel();

    // Starts the Windows installer at path if it is the one of the update, and of the product with this upgrade code
    static bool startInstaller(const QString& path, const Update& update, const QString& upgradeCode);

signals:
    void found();
    void percentChanged();
    // The program must quit now
    void started();
    void failed(bool controlled);

private:
    void download(const QUrl& url, qint64 limit, QIODevice* target, std::function<void(bool complete)> done);
    void askHost(std::function<void(bool controlled)> done);
    void fail(bool controlled = false);

    const Config m_Config;
    QNetworkAccessManager m_Network;
    std::optional<Update> m_Update;
    std::unique_ptr<QTemporaryDir> m_Folder;
    QFile m_File;
    QPointer<QNetworkReply> m_Download;
    int m_Percent = 0;
    bool m_Busy = false;
    bool m_Canceled = false;
};
