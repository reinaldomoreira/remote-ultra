#include "updater.h"
#include "brand.h"
#include "hosttoggle.h"
#include "internet.h"
#include "launcher.h"
#include "macupdate.h"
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

#include <memory>

#ifdef Q_OS_WIN32
#include <qt_windows.h>
#include <msi.h>
#include <msiquery.h>
#endif

#define LAST_CHECK "lastupdatecheck"
#define CHECK_INTERVAL_S (24 * 60 * 60)
#define MAX_FEED_SIZE (64 * 1024)
#define SERVER_TIMEOUT_MS 30000
#define FAILED_VARIABLE "REMOTE_ULTRA_UPDATE_FAILED"
#define STREAMING_MUTEX L"Local\\remote-ultra-streaming"
// shortcut: the host's default address, one on another is not asked; upgrade when the host can tell. On macOS, such a host is
// at least not stopped: it runs in its old version until the next login
#define HOST_ADDRESS "http://127.0.0.1:47989/serverinfo"
#define DOWNLOAD_NAME "/update.dmg" // where Config::updated is set, as that needs it before a feed is read

// In the user's profile, which other users can't change, unlike some temporary folders
static QString updatesFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/updates";
}

#ifdef Q_OS_WIN32
static const wchar_t* wide(const QString& text)
{
    return reinterpret_cast<const wchar_t*>(text.utf16());
}

// A portable copy never is. shortcut: a second, unpacked copy beside the installed one also passes and offers to update
// that one; compare the installed version if users keep such copies
static bool isInstalledByUs()
{
    wchar_t product[39];
    return QSettings::defaultFormat() != QSettings::IniFormat &&
            MsiEnumRelatedProductsW(wide('{' + Brand::value("windowsUpgradeCode") + '}'), 0, 0, product) == ERROR_SUCCESS;
}
#elif defined(Q_OS_DARWIN)
static bool isInstalledByUs()
{
    return QSettings::defaultFormat() != QSettings::IniFormat && !MacUpdate::runningApp().isEmpty();
}

static bool hostIsOn()
{
    return HostToggle::isAnyRunning() || HostToggle::state() == HostToggle::State::On;
}
#endif

Updater::Config Updater::Config::ours()
{
    Config config;
#if ((defined(Q_OS_WIN32) && defined(Q_PROCESSOR_X86_64)) || defined(Q_OS_DARWIN)) && defined(VERSION_STR)
    QFile file(":/remote_ultra/updates.json");
    const QJsonObject updates = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    if (isInstalledByUs()) {
        for (const QJsonValue& key : updates["publicKeys"].toArray()) {
            config.keys.append(QByteArray::fromBase64(key.toString().toLatin1()));
        }
    }
    config.homepage = Brand::value("homepage");
    config.feed = updates["feed"].toString().replace("SYSTEM", UpdateFeed::SYSTEM);
    config.version = VERSION_STR;
    config.host = QUrl(HOST_ADDRESS);
#ifdef Q_OS_DARWIN
    const auto app = std::make_shared<MacUpdate>(MacUpdate::runningApp());
    // Without a certificate, an update would take the permissions of the host
    config.canInstall = app->canReplace() && !updates["onlyTells"].toArray().contains(UpdateFeed::SYSTEM);
    config.prepare = [app](const QString& path, const Update& update) { return app->stage(path, update, hostIsOn()); };
    config.start = [app](const QString&, const Update&) { return app->install(QCoreApplication::applicationPid()); };
    config.isOpenElsewhere = MacUpdate::isRunningElsewhere;
    config.updated = [](bool hostAnswers) {
        return HostToggle::isRunning() || ((hostAnswers || !HostToggle::isAnyRunning()) && HostToggle::replaceOld());
    };
    config.problem = [app] { return app->problem(); };
#else
    config.start = [](const QString& path, const Update& update) {
        return startInstaller(path, update, Brand::value("windowsUpgradeCode"), QCoreApplication::applicationFilePath());
    };
#endif
#endif
    return config;
}

Updater::Updater(const Config& config, QObject* parent)
    : QObject(parent),
      m_Config(config)
{
    m_File.setFileName(updatesFolder() + DOWNLOAD_NAME);
    if (available() && !m_Config.updated) {
        // They brought this version, or were not installed
        QDir folder(updatesFolder());
        for (const QString& name : folder.entryList({ "*.msi" }, QDir::Files)) {
            folder.remove(name);
        }
    }
}

Updater::~Updater()
{
    if (m_Preparation) {
        m_Preparation->wait();
    }
}

void Updater::registerType()
{
    if (Launcher::isLaunchedProcess()) {
        markStreaming(true); // these windows only stream, and use the files of the app until they close
    }
    qmlRegisterSingletonType<Updater>("Updater", 1, 0, "Updater",
                                      [](QQmlEngine*, QJSEngine*) -> QObject* {
                                          return new Updater();
                                      });
}

void Updater::markStreaming(bool streaming)
{
#ifdef Q_OS_WIN32
    static HANDLE mark = nullptr;
    if (mark) {
        CloseHandle(mark);
    }
    mark = streaming ? CreateMutexW(nullptr, FALSE, STREAMING_MUTEX) : nullptr;
#else
    Q_UNUSED(streaming)
#endif
}

bool Updater::available() const
{
    return !m_Config.keys.isEmpty() && !Launcher::isLaunchedProcess();
}

bool Updater::canInstall() const
{
    return m_Config.canInstall;
}

bool Updater::resetsHostPermissions() const
{
#ifdef Q_OS_DARWIN
    return hostIsOn() && !MacUpdate::hasCertificate(MacUpdate::runningApp());
#else
    return false;
#endif
}

QString Updater::version() const
{
    return m_Update ? m_Update->version : QString();
}

QString Updater::problem() const
{
    return m_Problem;
}

int Updater::percent() const
{
    return m_Percent;
}

void Updater::check()
{
    if (!available() || m_Busy) {
        return;
    }
    if (qEnvironmentVariableIsSet(FAILED_VARIABLE)) {
        qunsetenv(FAILED_VARIABLE);
        emit failed(false);
        return;
    }
    if (!m_Config.updated || !m_File.exists()) {
        look();
        return;
    }
    // It brought this version
    m_Busy = true;
    askForStreams([this](bool streaming) {
        m_Busy = false;
        if (streaming) {
            return;
        }
        if (m_Config.updated(m_HostAnswers)) {
            m_File.remove();
        }
        else {
            qWarning() << "Update: the host is not replaced yet";
        }
        look();
    });
}

void Updater::look()
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 last = QSettings().value(LAST_CHECK).toLongLong();
    if (!StreamingPreferences::get()->checkForUpdates || !Internet::allowed() ||
            (last <= now && now < last + CHECK_INTERVAL_S)) {
        return;
    }

    m_Busy = true;
    askForStreams([this, now](bool streaming) {
        if (streaming) {
            m_Busy = false;
            return;
        }
        QSettings().setValue(LAST_CHECK, now); // also if it fails: once a day is what we promise
        const QUrl address(m_Config.homepage + m_Config.feed);
        const auto feed = std::make_shared<QBuffer>();
        const auto signature = std::make_shared<QBuffer>();
        feed->open(QIODevice::ReadWrite);
        signature->open(QIODevice::ReadWrite);
        download(address, MAX_FEED_SIZE, feed.get(), [this, address, feed, signature](bool hasFeed) {
            if (!hasFeed) {
                m_Busy = false;
                return;
            }
            download(QUrl(address.toString() + ".sig"), MAX_FEED_SIZE, signature.get(), [this, feed, signature](bool hasSignature) {
                m_Busy = false;
                if (!hasSignature) {
                    return;
                }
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

    askForStreams([this](bool streaming) {
        QDir().mkpath(updatesFolder());
        if (!m_Config.updated) {
            // Under its public name: to add or remove a part later, Windows accepts only a file of the name that it installed
            m_File.setFileName(updatesFolder() + '/' + m_Update->url.fileName());
        }
        m_File.remove();
        if (streaming || m_Canceled || !m_File.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            fail(streaming);
            return;
        }
        download(m_Update->url, m_Update->size, &m_File, [this](bool complete) {
            const bool saved = m_File.flush();
            m_File.close();
            if (!complete || !saved) {
                fail();
                return;
            }
            if (!m_Config.prepare) {
                start();
                return;
            }
            m_Preparation.reset(QThread::create([this] { m_Prepared = m_Config.prepare(m_File.fileName(), *m_Update); }));
            connect(m_Preparation.get(), &QThread::finished, this, [this] { m_Prepared ? start() : fail(false, m_Config.problem()); });
            m_Preparation->start();
        });
    });
}

void Updater::start()
{
    // A stream may have begun meanwhile
    askForStreams([this](bool streaming) {
        if (streaming || m_Canceled) {
            fail(streaming);
            return;
        }
        if (!m_Config.start(m_File.fileName(), *m_Update)) {
            fail(false, m_Config.problem());
            return;
        }
        emit started();
    });
}

void Updater::cancel()
{
    m_Canceled = true;
    if (m_Download) {
        m_Download->abort();
    }
}

void Updater::fail(bool streaming, const QString& problem)
{
    m_Problem = problem;
    m_File.remove();
    m_Busy = false;
    if (!m_Canceled) {
        emit failed(streaming);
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
    request.setRawHeader("Accept-Language", "en"); // instead of the user's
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

void Updater::askForStreams(std::function<void(bool)> done)
{
#ifdef Q_OS_WIN32
    if (const HANDLE window = OpenMutexW(SYNCHRONIZE, FALSE, STREAMING_MUTEX)) {
        CloseHandle(window);
        done(true);
        return;
    }
#endif
    if (m_Config.isOpenElsewhere && m_Config.isOpenElsewhere()) {
        done(true);
        return;
    }

    QNetworkRequest request(m_Config.host);
    request.setTransferTimeout(m_Config.hostTimeoutMs);
    // Another program may have that port: no way from there to the internet, and no endless answer
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto network = new QNetworkAccessManager(this);
    network->setProxy(QNetworkProxy::NoProxy);
    QNetworkReply* reply = network->get(request);
    reply->setReadBufferSize(MAX_FEED_SIZE);
    connect(reply, &QNetworkReply::finished, this, [this, network, reply, done] {
        network->deleteLater();
        const QByteArray answer = reply->readAll();
        m_HostAnswers = answer.contains("SUNSHINE_SERVER_");
        // Without an answer in time (the error depends on Qt's version), better to wait
        done(reply->error() == QNetworkReply::OperationCanceledError || reply->error() == QNetworkReply::TimeoutError ||
             answer.contains("SUNSHINE_SERVER_BUSY") || answer.contains("<RuStreaming>1"));
    });
}

#ifdef Q_OS_WIN32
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

bool Updater::startInstaller(const QString& path, const Update& update, const QString& upgradeCode, const QString& client)
{
#ifdef Q_OS_WIN32
    // From here to the end of the installation the file can't be opened for writing, replaced or moved: the script that
    // waits for the installer inherits the handle. A program that already runs as this user has other ways; only a signed
    // .msi, whose publisher Windows shows, would help against those.
    SECURITY_ATTRIBUTES inherited { sizeof(inherited), nullptr, TRUE };
    const HANDLE handle = CreateFileW(wide(QDir::toNativeSeparators(path)), GENERIC_READ, FILE_SHARE_READ, &inherited, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        qWarning() << "Update: unable to lock the installer:" << GetLastError();
        return false;
    }
    const auto unlock = qScopeGuard([handle] { CloseHandle(handle); });

    // Where the file really is: a junction in the path could lead elsewhere the next time
    wchar_t realPath[MAX_PATH * 2];
    const DWORD length = GetFinalPathNameByHandleW(handle, realPath, ARRAYSIZE(realPath), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length == 0 || length >= ARRAYSIZE(realPath)) {
        return false;
    }
    const QString file = QString::fromWCharArray(realPath, int(length)).replace("\\\\?\\UNC\\", "\\\\").remove("\\\\?\\");

    if (!update.matches(file)) {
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
    // REOPEN makes the installer open the new version. After a "no" to Windows it runs nothing of ours, so this script opens
    // the client again: like us, never with the rights that Windows gives the installer. 1641 and 3010: installed, but
    // Windows has to restart. Start-Process hands on no handles, or the client would keep the file locked.
    const QString script = R"(
        $installer = Start-Process "$env:REMOTE_ULTRA_SYSTEM\msiexec.exe" "/i `"$env:REMOTE_ULTRA_INSTALLER`" /passive /norestart REOPEN=1" -PassThru
        $null = $installer.Handle # without it, there is no exit code
        Wait-Process -InputObject $installer
        if ($installer.ExitCode -notin 0, 1641, 3010) {
            $env:)" FAILED_VARIABLE R"( = 1
            Start-Process $env:REMOTE_ULTRA_CLIENT
        })";
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    // Not the user's modules, nor those of a newer PowerShell
    environment.insert("PSModulePath", QString::fromWCharArray(system) + "\\WindowsPowerShell\\v1.0\\Modules");
    environment.insert("REMOTE_ULTRA_SYSTEM", QString::fromWCharArray(system));
    environment.insert("REMOTE_ULTRA_INSTALLER", file);
    environment.insert("REMOTE_ULTRA_CLIENT", QDir::toNativeSeparators(client));
    QProcess process;
    process.setProgram(QString::fromWCharArray(system) + "\\WindowsPowerShell\\v1.0\\powershell.exe");
    process.setArguments({ "-NoProfile", "-NonInteractive", "-Command", script });
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(QString::fromWCharArray(system)); // ours is in the way of the installer
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
        arguments->inheritHandles = TRUE;
        arguments->flags |= CREATE_NO_WINDOW;
    });
    AllowSetForegroundWindow(ASFW_ANY); // or the question of Windows may stay behind other windows, as the script is not in front
    return process.startDetached();
#else
    Q_UNUSED(path)
    Q_UNUSED(update)
    Q_UNUSED(upgradeCode)
    Q_UNUSED(client)
    return false;
#endif
}
