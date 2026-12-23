#include "product.h"
#include "brand.h"
#include "hosttoggle.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QtQml>

#ifdef Q_OS_WIN32
#include <qt_windows.h>
#include <shlobj.h>
#endif

// shortcut: the page's default port, a host with another base port needs its tray menu; upgrade when the host can tell
#define HOST_PAGE_PORT 47990
// Not "localhost", which can also mean ::1, where the host does not listen by default and another program could
#define HOST_PAGE_ADDRESS "127.0.0.1"
#define HOST_UNIT "app-dev.lizardbyte.app.Sunshine.service"
#define ATTEMPT_INTERVAL_MS 500
#define PAGE_TIMEOUT_MS 30000

#ifdef Q_OS_WIN32
static QString programFiles()
{
    // Not the environment variable, which the user can change
    PWSTR path = nullptr;
    const QString found = SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &path)) ?
                QString::fromWCharArray(path) : QString();
    CoTaskMemFree(path);
    return found;
}
#endif

#if defined(Q_OS_UNIX) && !defined(Q_OS_DARWIN)
static QString unitPath()
{
    QProcess process;
    process.start("/usr/bin/systemctl", { "--user", "show", "--property=FragmentPath", "--value", HOST_UNIT });
    process.waitForFinished(2000);
    return QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
}
#endif

Product::Product(QObject* parent)
    : QObject(parent)
{
#if defined(Q_OS_WIN32)
    const QSettings service("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Services\\" + Brand::value("windowsService"),
                            QSettings::NativeFormat);
    m_Host = findWindowsHost(service.value("ImagePath").toString(), programFiles());
#elif defined(Q_OS_DARWIN)
    m_HostInstalled = HostToggle::state() != HostToggle::State::Unavailable;
#else
    const QString dir = QCoreApplication::applicationDirPath();
    if (dir.startsWith("/opt/")) { // spares everyone else the call
        m_Host = findLinuxHost(dir, "/usr/bin/sunshine", unitPath());
    }
#endif
}

void Product::registerType()
{
    qmlRegisterSingletonType<Product>("Product", 1, 0, "Product",
                                      [](QQmlEngine*, QJSEngine*) -> QObject* {
                                          return new Product();
                                      });
}

std::optional<Product::Host> Product::findWindowsHost(const QString& servicePath, const QString& programFiles)
{
    // Elsewhere, ordinary users may be able to replace the program
    const QString service = QDir::cleanPath(QDir::fromNativeSeparators(QString(servicePath).remove('"')));
    const QString helper = "/tools/sunshinesvc.exe";
    if (programFiles.isEmpty() || !service.endsWith(helper, Qt::CaseInsensitive) ||
            !service.startsWith(QDir::cleanPath(QDir::fromNativeSeparators(programFiles)) + '/', Qt::CaseInsensitive)) {
        return std::nullopt;
    }

    const QString host = service.chopped(helper.size()) + "/sunshine.exe";
    if (!QFileInfo(host).isFile()) {
        return std::nullopt;
    }
    return Host { host, { "--shortcut" } };
}

std::optional<Product::Host> Product::findLinuxHost(const QString& clientDir, const QString& hostPath, const QString& unitPath)
{
    // A unit in the user's folder comes first for systemd, and Sunshine's AppImage puts one there
    if (!unitPath.startsWith("/usr/lib/systemd/user/") ||
            !clientDir.startsWith("/opt/" + Brand::value("slug") + '/') || !QFileInfo(hostPath).isExecutable()) {
        return std::nullopt;
    }
    return Host { "/usr/bin/systemctl", { "--user", "start", HOST_UNIT } };
}

QString Product::homepage() const
{
    return Brand::value("homepage");
}

bool Product::hostInstalled() const
{
    return m_HostInstalled || m_Host.has_value();
}

#ifdef Q_OS_DARWIN
void Product::openHost()
{
    // The user can also open the host without us, and must be able to stop it here. One from before an update does not count.
    if (HostToggle::isRunning()) {
        emit hostIsOn();
        return;
    }
    switch (HostToggle::state()) {
    case HostToggle::State::Off:
        emit hostIsOff();
        break;
    case HostToggle::State::On:
        emit hostIsOn();
        break;
    case HostToggle::State::NeedsApproval:
        emit hostNeedsApproval();
        break;
    case HostToggle::State::Unavailable:
        emit hostNotChanged();
        break;
    }
}

void Product::turnHostOn()
{
    if (m_OpeningHost) {
        return;
    }
    // One that the user opened by hand is left alone: registering it for every login needs a yes
    if (HostToggle::isRunning() || HostToggle::turnOn()) {
        m_OpeningHost = true;
        openPage(QDeadlineTimer(PAGE_TIMEOUT_MS));
    }
    else if (HostToggle::state() == HostToggle::State::NeedsApproval) {
        emit hostNeedsApproval();
    }
    else {
        emit hostNotChanged();
    }
}

void Product::turnHostOff()
{
    m_OpeningHost = false; // stops waiting for the page
    if (!HostToggle::turnOff()) {
        emit hostNotChanged();
    }
}

void Product::openHostApproval()
{
    HostToggle::openSettings();
}
#else
void Product::turnHostOn() {}
void Product::turnHostOff() {}
void Product::openHostApproval() {}

void Product::openHost()
{
    if (!m_Host || m_OpeningHost) {
        return;
    }
    m_OpeningHost = true;

    auto process = new QProcess(this);
    process->setProgram(m_Host->program);
    process->setArguments(m_Host->arguments);
    // The host looks for its files in the current folder
    process->setWorkingDirectory(QFileInfo(m_Host->program).path());
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            m_OpeningHost = false;
            emit hostFailed();
        }
    });
    // Its exit code tells nothing: --shortcut always returns 1
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, process] {
        process->deleteLater();
        openPage(QDeadlineTimer(PAGE_TIMEOUT_MS));
    });
    process->start();
}
#endif

// The browser would show an error while the host still starts
void Product::openPage(QDeadlineTimer deadline)
{
    if (!m_OpeningHost) {
        return;
    }
    auto socket = new QTcpSocket(this);
    connect(socket, &QTcpSocket::stateChanged, this, [this, socket, deadline](QAbstractSocket::SocketState state) {
        if (state != QAbstractSocket::ConnectedState && state != QAbstractSocket::UnconnectedState) {
            return;
        }
        socket->disconnect(this);
        socket->deleteLater();

        bool isHost = state == QAbstractSocket::ConnectedState;
#ifdef Q_OS_DARWIN
        // Another program on the port, such as stock Sunshine, keeps ours from starting
        isHost = isHost && HostToggle::isRunning();
#endif
        if (isHost) {
            m_OpeningHost = false;
            QDesktopServices::openUrl(QUrl(QString("https://" HOST_PAGE_ADDRESS ":%1").arg(HOST_PAGE_PORT)));
        }
        else if (!deadline.hasExpired()) {
            QTimer::singleShot(ATTEMPT_INTERVAL_MS, this, [this, deadline] { openPage(deadline); });
        }
        else {
            m_OpeningHost = false;
            emit hostFailed();
        }
    });
    socket->connectToHost(HOST_PAGE_ADDRESS, HOST_PAGE_PORT);
}
