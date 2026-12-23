#pragma once

#include "updatefeed.h"

#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QThread>

#include <functional>
#include <memory>

class QNetworkReply;

// Offers and installs newer versions of the program that our Windows installer (x64) put here, or of our app for macOS.
// packaging/updates.json says where the feed is and who may sign it: without a key there, this does nothing.
class Updater : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool canInstall READ canInstall CONSTANT)
    Q_PROPERTY(QString version READ version NOTIFY found)
    Q_PROPERTY(int percent READ percent NOTIFY percentChanged)
    Q_PROPERTY(QString problem READ problem NOTIFY failed)

public:
    struct Config
    {
        QString homepage;
        QString feed; // below the home page
        QList<QByteArray> keys;
        QString version;
        QUrl host; // of the host on this computer
        std::function<bool(const QString& path, const Update& update)> start;
        int hostTimeoutMs = 5000;
        // Only on macOS:
        std::function<bool(const QString& path, const Update& update)> prepare; // takes seconds, on a thread of its own
        std::function<bool()> isOpenElsewhere;
        std::function<bool()> isHostRunning;
        std::function<bool()> updated; // once in the new version, while nobody streams; again later if it returns false
        std::function<QString()> problem = [] { return QString(); }; // what the user can do if prepare or start failed
        bool canInstall = true;

        static Config ours();
    };

    explicit Updater(const Config& config = Config::ours(), QObject* parent = nullptr);
    ~Updater() override;

    static void registerType();
    // For the other processes of this app: no update while one of them streams. A process has one stream at a time
    static void markStreaming(bool streaming);

    bool available() const;
    // Otherwise it only tells the user of a newer version
    bool canInstall() const;
    QString version() const;
    int percent() const;
    // What the user can do about the last failure, or empty
    QString problem() const;

    // Ends the last update if that is still to do, then looks for a newer version if the user allows it, the last look was
    // a day ago and this computer is in no stream
    Q_INVOKABLE void check();
    // Whether macOS will forget, with this update, that the host here may record the screen and control the Mac
    Q_INVOKABLE bool resetsHostPermissions() const;
    // Downloads the version found and starts its installer
    Q_INVOKABLE void install();
    Q_INVOKABLE void cancel();

    // The port that the host's settings file names, or its default
    static quint16 hostPort(const QString& settings);

    // Starts the Windows installer at path if it is the one of the update, and of the product with this upgrade code
    static bool startInstaller(const QString& path, const Update& update, const QString& upgradeCode);

signals:
    void found();
    void percentChanged();
    // The program must quit now
    void started();
    void failed(bool streaming);

private:
    void download(const QUrl& url, qint64 limit, QIODevice* target, std::function<void(bool complete)> done);
    // Whether somebody controls this computer, or it shows another one in a window of its own
    void askForStreams(std::function<void(bool streaming)> done);
    void look();
    void start();
    void fail(bool streaming = false, const QString& problem = QString());

    const Config m_Config;
    QNetworkAccessManager m_Network;
    std::optional<Update> m_Update;
    QFile m_File;
    QPointer<QNetworkReply> m_Download;
    std::unique_ptr<QThread> m_Preparation;
    bool m_Prepared = false;
    QString m_Problem;
    int m_Percent = 0;
    bool m_Busy = false;
    bool m_Canceled = false;
};
