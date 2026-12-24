#include "invitelink.h"
#include "brand.h"
#include "launcher.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QGuiApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QUuid>
#include <QWindow>
#include <QtQml>

#ifdef Q_OS_WIN32
#include <qt_windows.h>
#endif

#include <stdio.h>
#include <string.h>

#define CODE "([A-Za-z0-9_-]{44})"
#define MESSAGE_BYTES 45 // the code and a line feed
#define ACCEPTED "ok"
#define CONNECTION_TIMEOUT_MS 2000
#define ATTEMPT_INTERVAL_MS 100
#define RETRY_INTERVAL_MS 5000

static bool isCode(const QString& text)
{
    static const QRegularExpression code("\\A" CODE "\\z");
    return code.match(text).hasMatch();
}

static QString settingsId()
{
    return QCryptographicHash::hash(QSettings().fileName().toUtf8(), QCryptographicHash::Sha256).toHex();
}

QString InviteOpener::page()
{
    return page(Brand::optional("invitePage"), qEnvironmentVariable("REMOTE_ULTRA_INVITE_PAGE"));
}

QString InviteOpener::page(const QString& ours, const QString& forTests)
{
    static const QRegularExpression loopback("\\Ahttp://127\\.0\\.0\\.1:[0-9]{1,5}/invite/\\z");
    static const QRegularExpression address("\\Ahttps://[a-z0-9.-]+(:[0-9]{1,5})?/([A-Za-z0-9._-]+/)*\\z");
    return loopback.match(forTests).hasMatch() ? forTests : address.match(ours).hasMatch() ? ours : QString();
}

QString InviteOpener::parse(const QString& text, const QString& page)
{
    if (page.isEmpty()) {
        return {};
    }
    const QRegularExpression link("\\A(?:" + QRegularExpression::escape(page + '#') + "|" +
                                  QRegularExpression::escape(Brand::value("scheme") + ":invite/") + ")?" CODE "\\z");
    return link.match(text).captured(1);
}

bool InviteOpener::takeArguments(int& argc, char** argv, const QString& page, QString& code)
{
    if (argc < 2 || strcmp(argv[1], "invite") != 0) {
        return true;
    }
    code = argc == 3 ? parse(QString::fromLocal8Bit(argv[2]), page) : QString();
    argc = 1;
    argv[1] = nullptr;
    if (code.isEmpty()) {
        fputs("This is not a valid invitation\n", stderr);
        return false;
    }

#ifdef Q_OS_WIN32
    // It is the browser's, and a portable.dat there would change the settings that are used
    wchar_t program[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, program, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        QDir::setCurrent(QFileInfo(QString::fromWCharArray(program, int(length))).path());
    }
#endif
    return true;
}

InviteOpener::InviteOpener(const QString& page, const QString& code, QObject* parent)
    : QObject(parent),
      m_Page(page),
      m_Code(code),
      m_Settings(settingsId()),
      m_Lock(m_Settings, HostLock::Purpose::Invitations)
{
    m_Retry.setInterval(RETRY_INTERVAL_MS);
    connect(&m_Retry, &QTimer::timeout, this, [this] {
        if (becomeReceiver()) {
            m_Retry.stop();
        }
    });
    // A code that comes now would be lost. The lock stays until all is saved, and the next process waits for it
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        m_Thread.quit();
        m_Thread.wait();
    });
}

InviteOpener::~InviteOpener()
{
    m_Thread.quit();
    m_Thread.wait();
}

void InviteOpener::registerType()
{
    qmlRegisterSingletonInstance("InviteOpener", 1, 0, "InviteOpener", this);
}

bool InviteOpener::start(bool mainWindow, int timeoutMs)
{
    if (!available()) {
        return true;
    }
    // macOS gives a link to any process of the app that runs, also to one that streams
    QCoreApplication::instance()->installEventFilter(this);
    if (!mainWindow) {
        return true;
    }

    QDeadlineTimer deadline(timeoutMs);
    while (!becomeReceiver()) {
        if (m_Code.isEmpty()) {
            m_Retry.start(); // the user opened a second window: it takes over when the first one closes
            return true;
        }
        if (handOver()) {
            return false;
        }
        if (deadline.hasExpired()) {
            qCritical() << "The app is already open, but did not take the invitation";
            return false;
        }
        QThread::msleep(ATTEMPT_INTERVAL_MS);
    }
    return true;
}

bool InviteOpener::becomeReceiver()
{
    if (!m_Lock.tryLock()) {
        return false;
    }
    if (!listen()) {
        qWarning() << "Invitation links will open a window of their own";
        m_Lock.unlock();
    }
    return true;
}

bool InviteOpener::listen()
{
    auto server = new QLocalServer;
    server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server, &QLocalServer::newConnection, server, [this, server] {
        while (QLocalSocket* socket = server->nextPendingConnection()) {
            socket->setReadBufferSize(MESSAGE_BYTES + 1);
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(CONNECTION_TIMEOUT_MS, socket, &QLocalSocket::abort);
            const auto receive = [this, socket] {
                if (socket->bytesAvailable() < MESSAGE_BYTES) {
                    return;
                }
                const QByteArray message = socket->readAll();
                const QString code = QString::fromLatin1(message.left(MESSAGE_BYTES - 1));
                if (message.size() != MESSAGE_BYTES || !message.endsWith('\n') || !isCode(code)) {
                    socket->abort();
                    return;
                }
                disconnect(socket, &QLocalSocket::readyRead, nullptr, nullptr);
                QMetaObject::invokeMethod(this, [this, code] { open(code); }, Qt::QueuedConnection);
                socket->write(ACCEPTED);
                socket->flush();
            };
            connect(socket, &QLocalSocket::readyRead, socket, receive);
            receive(); // what came before the connection to the signal
        }
    });

    server->moveToThread(&m_Thread);
    connect(&m_Thread, &QThread::finished, server, &QObject::deleteLater);
    m_Thread.start();

    // Random, and told only in the user's own folder: another user could take a known name first
    QString address;
    QMetaObject::invokeMethod(server, [server, &address] {
        if (server->listen(QUuid::createUuid().toString(QUuid::Id128))) {
            address = server->fullServerName();
        }
        else {
            qWarning() << "Can't listen for invitations:" << server->errorString();
        }
    }, Qt::BlockingQueuedConnection);

    QSaveFile file(hostFilePath(m_Settings, "invitations"));
    return !address.isEmpty() && file.open(QIODevice::WriteOnly) && file.write(address.toUtf8()) > 0 && file.commit();
}

bool InviteOpener::handOver() const
{
    QFile file(hostFilePath(m_Settings, "invitations"));
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    QLocalSocket socket;
    socket.connectToServer(QString::fromUtf8(file.readAll()));
    if (!socket.waitForConnected(CONNECTION_TIMEOUT_MS)) {
        return false;
    }

#ifdef Q_OS_WIN32
    // The click was meant for this process, and only it can let the other one come to the front
    ULONG process;
    if (GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(socket.socketDescriptor()), &process)) {
        AllowSetForegroundWindow(process);
    }
#endif

    socket.write(m_Code.toLatin1() + '\n');
    socket.flush();
    return socket.waitForReadyRead(CONNECTION_TIMEOUT_MS) && socket.readAll() == ACCEPTED;
}

void InviteOpener::open(const QString& code)
{
    m_Code = code;
    emit codeChanged();

    // shortcut: Wayland may only mark the window as wanting attention, until the second process passes its activation token
    for (QWindow* window : QGuiApplication::topLevelWindows()) {
        if (window->isVisible() && !window->transientParent()) { // it is hidden during a stream
            window->setWindowStates(window->windowStates() & ~Qt::WindowMinimized);
            window->raise();
            window->requestActivate();
        }
    }
}

bool InviteOpener::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::FileOpen) {
        const QUrl url = static_cast<QFileOpenEvent*>(event)->url();
        if (url.scheme() == Brand::value("scheme")) {
            const QString code = parse(url.toString(QUrl::FullyEncoded));
            if (code.isEmpty()) {
                qWarning() << "Refused an invitation link that is not valid";
            }
            else if (m_Lock.isLocked()) {
                open(code);
            }
            else {
                Launcher::startMainWindow({ "invite", code });
            }
            return true;
        }
    }
    return QObject::eventFilter(watched, event);
}

bool InviteOpener::available() const
{
    return !m_Page.isEmpty();
}

QString InviteOpener::code() const
{
    return m_Code;
}

QString InviteOpener::parse(const QString& text) const
{
    return parse(text, m_Page);
}

void InviteOpener::clear()
{
    if (!m_Code.isEmpty()) {
        m_Code.clear();
        emit codeChanged();
    }
}
