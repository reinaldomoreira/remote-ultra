#include "updater.h"
#include "brand.h"
#include "internet.h"
#include "launcher.h"
#include "settings/streamingpreferences.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QProcess>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QtQml>

#ifdef Q_OS_WIN32
#include <qt_windows.h>
#include <msi.h>
#include <msiquery.h>
#endif

#define LAST_CHECK "lastupdatecheck"
#define CHECK_INTERVAL_S (24 * 60 * 60)
#define MAX_FEED_SIZE (64 * 1024)
#define SERVER_TIMEOUT_MS 30000
#define HOST_TIMEOUT_MS 5000
// shortcut: the host's default port, one on another port is not asked; upgrade when the host can tell
#define HOST_ADDRESS "http://127.0.0.1:47989/serverinfo"

static QString updatesFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/updates";
}

Updater::Config Updater::Config::ours()
{
    Config config;
#if defined(Q_OS_WIN32) && defined(Q_PROCESSOR_X86_64) && defined(VERSION_STR)
    QFile file(":/remote_ultra/updates.json");
    const QJsonObject updates = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    if (QSettings::defaultFormat() != QSettings::IniFormat) { // the installer would not touch a portable copy
        for (const QJsonValue& key : updates["publicKeys"].toArray()) {
            config.keys.append(QByteArray::fromBase64(key.toString().toLatin1()));
        }
    }
    config.homepage = Brand::value("homepage");
    config.feed = updates["feed"].toString();
    config.version = VERSION_STR;
    config.host = QUrl(HOST_ADDRESS);
    config.start = [](const QString& path, const Update& update) {
        return startInstaller(path, update, Brand::value("windowsUpgradeCode"));
    };
#endif
    return config;
}

Updater::Updater(const Config& config, QObject* parent)
    : QObject(parent),
      m_Config(config)
{
    if (available()) {
        QDir(updatesFolder()).removeRecursively(); // the installer that brought this version
    }
}

void Updater::registerType()
{
    qmlRegisterSingletonType<Updater>("Updater", 1, 0, "Updater",
                                      [](QQmlEngine*, QJSEngine*) -> QObject* {
                                          return new Updater();
                                      });
}

bool Updater::available() const
{
    return !m_Config.keys.isEmpty() && !Launcher::isLaunchedProcess();
}

QString Updater::version() const
{
    return m_Update ? m_Update->version : QString();
}

int Updater::percent() const
{
    return m_Percent;
}

void Updater::check()
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 last = QSettings().value(LAST_CHECK).toLongLong();
    if (!available() || m_Busy || !StreamingPreferences::get()->checkForUpdates || !Internet::allowed() ||
            (last <= now && now < last + CHECK_INTERVAL_S)) {
        return;
    }

    m_Busy = true;
    askHost([this, now](bool controlled) {
        if (controlled) {
            m_Busy = false;
            return;
        }
        const QUrl address(m_Config.homepage + m_Config.feed);
        const auto feed = std::make_shared<QBuffer>();
        const auto signature = std::make_shared<QBuffer>();
        feed->open(QIODevice::ReadWrite);
        signature->open(QIODevice::ReadWrite);
        download(address, MAX_FEED_SIZE, feed.get(), [this, now, address, feed, signature](bool hasFeed) {
            if (!hasFeed) {
                m_Busy = false;
                return;
            }
            download(QUrl(address.toString() + ".sig"), MAX_FEED_SIZE, signature.get(), [this, now, feed, signature](bool hasSignature) {
                m_Busy = false;
                if (!hasSignature) {
                    return;
                }
                QSettings().setValue(LAST_CHECK, now);
                m_Update = UpdateFeed::read(feed->data(), signature->data(), m_Config.keys, m_Config.homepage, m_Config.version);
                if (m_Update) {
                    emit found();
                }
            });
        });
    });
}

void Updater::install()
{
    if (!m_Update || m_Busy) {
        return;
    }
    m_Busy = true;
    m_Canceled = false;
    m_Percent = 0;
    emit percentChanged();

    askHost([this](bool controlled) {
        // In the user's profile, which other users can't change, unlike some temporary folders
        QDir().mkpath(updatesFolder());
        m_Folder = std::make_unique<QTemporaryDir>(updatesFolder() + "/XXXXXX");
        m_File.setFileName(m_Folder->filePath("update.msi"));
        if (controlled || m_Canceled || !m_Folder->isValid() || !m_File.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            fail(controlled);
            return;
        }
        download(m_Update->url, m_Update->size, &m_File, [this](bool complete) {
            const bool saved = m_File.flush();
            m_File.close();
            if (!complete || !saved) {
                fail();
                return;
            }
            // Somebody may have connected meanwhile
            askHost([this](bool controlled) {
                if (controlled || m_Canceled || !m_Config.start(m_File.fileName(), *m_Update)) {
                    fail(controlled);
                    return;
                }
                m_Folder->setAutoRemove(false); // the installer reads it
                emit started();
            });
        });
    });
}

void Updater::cancel()
{
    m_Canceled = true;
    if (m_Download) {
        m_Download->abort();
    }
}

void Updater::fail(bool controlled)
{
    m_File.close();
    m_Folder.reset();
    m_Busy = false;
    if (!m_Canceled) {
        emit failed(controlled);
    }
}

void Updater::download(const QUrl& url, qint64 limit, QIODevice* target, std::function<void(bool)> done)
{
    if (!Internet::allowed()) {
        done(false);
        return;
    }

    QNetworkRequest request(url);
    request.setTransferTimeout(SERVER_TIMEOUT_MS);
    // GitHub sends us on to other servers: signature and hash decide, not the address. Never from https to http
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = m_Network.get(request);
    m_Download = reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, limit, target] {
        const QByteArray data = reply->readAll();
        if (target->pos() + data.size() > limit || target->write(data) != data.size()) {
            reply->abort();
            return;
        }
        const int percent = int(target->pos() * 100 / limit);
        if (percent != m_Percent) {
            m_Percent = percent;
            emit percentChanged();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [reply, done] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Update:" << reply->errorString();
        }
        done(reply->error() == QNetworkReply::NoError);
    });
}

void Updater::askHost(std::function<void(bool)> done)
{
    QNetworkRequest request(m_Config.host);
    request.setTransferTimeout(HOST_TIMEOUT_MS);
    auto network = new QNetworkAccessManager(this);
    network->setProxy(QNetworkProxy::NoProxy);
    QNetworkReply* reply = network->get(request);
    connect(reply, &QNetworkReply::finished, this, [network, reply, done] {
        network->deleteLater();
        // Without an answer in time, better to wait
        done(reply->error() == QNetworkReply::OperationCanceledError || reply->readAll().contains("SUNSHINE_SERVER_BUSY"));
    });
}

#ifdef Q_OS_WIN32
static const wchar_t* wide(const QString& text)
{
    return reinterpret_cast<const wchar_t*>(text.utf16());
}

static QString readProperty(MSIHANDLE database, const QString& name)
{
    PMSIHANDLE view, record;
    wchar_t value[64];
    DWORD length = ARRAYSIZE(value);
    const QString query = "SELECT `Value` FROM `Property` WHERE `Property`='" + name + "'";
    if (MsiDatabaseOpenViewW(database, wide(query), &view) != ERROR_SUCCESS || MsiViewExecute(view, 0) != ERROR_SUCCESS ||
            MsiViewFetch(view, &record) != ERROR_SUCCESS || MsiRecordGetStringW(record, 1, value, &length) != ERROR_SUCCESS) {
        return QString();
    }
    return QString::fromWCharArray(value, int(length));
}
#endif

bool Updater::startInstaller(const QString& path, const Update& update, const QString& upgradeCode)
{
#ifdef Q_OS_WIN32
    const QString file = QDir::toNativeSeparators(path);

    // From here to the end of the installation nobody can change the file: the installer inherits the handle
    SECURITY_ATTRIBUTES inherited { sizeof(inherited), nullptr, TRUE };
    const HANDLE handle = CreateFileW(wide(file), GENERIC_READ, FILE_SHARE_READ, &inherited, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        qWarning() << "Update: unable to lock the installer:" << GetLastError();
        return false;
    }
    const auto unlock = qScopeGuard([handle] { CloseHandle(handle); });

    if (!update.matches(path)) {
        qWarning() << "Update: this is not the file of the feed";
        return false;
    }
    {
        PMSIHANDLE database;
        if (MsiOpenDatabaseW(wide(file), MSIDBOPEN_READONLY, &database) != ERROR_SUCCESS ||
                readProperty(database, "ProductVersion") != update.version ||
                readProperty(database, "UpgradeCode").compare('{' + upgradeCode + '}', Qt::CaseInsensitive) != 0) {
            qWarning() << "Update: this installer is for another product or version";
            return false;
        }
    }

    wchar_t system[MAX_PATH];
    if (GetSystemDirectoryW(system, ARRAYSIZE(system)) == 0) {
        return false;
    }
    QProcess installer;
    installer.setProgram(QString::fromWCharArray(system) + "\\msiexec.exe");
    installer.setArguments({ "/i", file, "/passive", "/norestart", "REOPEN=1" });
    installer.setWorkingDirectory(QString::fromWCharArray(system)); // ours is in the way of the installer
    installer.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
        arguments->inheritHandles = TRUE;
    });
    return installer.startDetached();
#else
    Q_UNUSED(path)
    Q_UNUSED(update)
    Q_UNUSED(upgradeCode)
    return false;
#endif
}
