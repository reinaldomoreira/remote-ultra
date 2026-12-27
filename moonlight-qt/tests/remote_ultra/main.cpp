#include "runner.h"
#include "remote_ultra/clipboardworker.h"
#include "remote_ultra/hostlock.h"
#include "remote_ultra/launcher.h"
#include "remote_ultra/reconnect.h"
#include "remote_ultra/tlssettings.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QSaveFile>
#include <QSslSocket>
#include <QStandardPaths>

#include <openssl/evp.h>

#ifdef Q_OS_DARWIN
#include <mach-o/dyld.h>
#endif

#ifndef Q_OS_WIN32
#include <sys/stat.h>
#endif

#include <memory>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The process that TestHostLock kills
static int holdLock()
{
    QStandardPaths::setTestModeEnabled(true);
    HostLock lock("killed", HostLock::Purpose::Launch);
    if (!lock.tryLock()) {
        return 1;
    }
    puts("locked");
    fflush(stdout);
    getchar();
    return 0;
}

#ifndef Q_OS_WIN32
// The child of TestHostLock: did it inherit the file?
static int hasOpen(const char* path)
{
    struct stat wanted;
    if (stat(path, &wanted) != 0) {
        return 1;
    }
    bool found = false;
    for (int fd = 0; fd < 1024; fd++) {
        struct stat info;
        found = found || (fstat(fd, &info) == 0 && info.st_dev == wanted.st_dev && info.st_ino == wanted.st_ino);
    }
    puts(found ? "yes" : "no");
    return 0;
}
#endif

// A window that TestHostLock opens and kills
static int openWindow(int id)
{
    QStandardPaths::setTestModeEnabled(true);
    QList<int> others { 1, 2, 3 };
    others.removeOne(id);
    HostLock window("together", HostLock::Purpose::Window, id);
    puts(WindowOpening("together", window, others, 0).first ? "first" : "not first");
    fflush(stdout);
    getchar();
    return 0;
}

// The process that TestLauncher starts
static int printLaunch(const char* path)
{
    QSaveFile file(QString::fromLocal8Bit(path));
    if (!file.open(QIODevice::WriteOnly)) {
        return 1;
    }
    file.write(Launcher::isContinuedStream() ? "continued" : Launcher::isLaunchedProcess() ? "launched" : "neither");
    return file.commit() ? 0 : 1;
}

// The process that TestReconnect starts
static int printAttempt()
{
    const auto& attempt = Reconnect::currentAttempt();
    puts(attempt ? qPrintable(QString::number(attempt->fullBitrateKbps)) : "none");
    puts(qEnvironmentVariableIsSet(Reconnect::ENVIRONMENT_VARIABLE) ? "inherited" : "cleared");
    return 0;
}

// The process that TestTlsSettings starts. It says what it found, so that a failure explains itself
static int useTls(const char* mode)
{
    if (!strcmp(mode, "builtin")) {
        TlsSettings::useBuiltin();
    }
    const bool cipherWorks = EVP_CIPHER_fetch(nullptr, "AES-128-GCM", nullptr) != nullptr;
    // Without a working OpenSSL, Qt takes the TLS of the system
    const QString backend = QSslSocket::activeBackend();
    printf("Cipher: %s, Qt's TLS: %s\n", cipherWorks ? "works" : "fails", qPrintable(backend));
#ifdef Q_OS_DARWIN
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char* path = _dyld_get_image_name(i);
        if (strstr(path, "libssl") || strstr(path, "libcrypto")) {
            puts(path);
        }
    }
#endif
    return !cipherWorks ? 1 : backend != "openssl" ? 2 : 0;
}

// The other app of TestClipboardSdl3: --copy or --copy-secret holds the text on the clipboard until it is killed, --copy-large one of that length,
// --paste prints what is there
static int useClipboard(QGuiApplication& app)
{
    const QString mode = app.arguments().at(1);
    if (mode == "--paste") {
        const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
        const QImage image = qvariant_cast<QImage>(mime->imageData());
        const QByteArray text = image.isNull() ? mime->text().toUtf8() : QByteArray::number(image.width()) + " wide";
        fwrite(text.constData(), 1, size_t(text.size()), stdout);
        return 0;
    }

    auto mime = new QMimeData;
    if (mode == "--copy-image") {
        QImage image(app.arguments().at(2).toInt(), 1, QImage::Format_RGB32);
        image.fill(Qt::red);
        mime->setImageData(image);
    }
    else {
        const QString text = app.arguments().at(2);
        mime->setText(mode == "--copy-large" ? QString(text.toInt(), 'a') : text);
    }
    if (mode == "--copy-secret") {
        mime->setData("x-kde-passwordManagerHint", "secret");
    }
    QGuiApplication::clipboard()->setMimeData(mime);
    return app.exec();
}

int main(int argc, char* argv[])
{
    // Never touch the real screen or clipboard of the machine that runs the tests, unless it is a throwaway one
    const bool usesClipboard = argc >= 2 && (!strncmp(argv[1], "--copy", 6) || !strcmp(argv[1], "--paste"));
    if (usesClipboard || !qEnvironmentVariableIsSet("REMOTE_ULTRA_TEST_PICTURES")) { // pictures of the pages need a screen for their shadows
        qputenv("QT_QPA_PLATFORM", usesClipboard && qEnvironmentVariableIsSet("REMOTE_ULTRA_TEST_X11") ? "xcb" : "offscreen");
    }
#ifdef Q_OS_WIN32
    qputenv("QT_QPA_FONTDIR", qgetenv("WINDIR") + "\\Fonts"); // offscreen has none of its own
#endif
    // Without a console, as in CI, Qt on Windows would send the results to the debugger
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    // As the client does: without it, TLS may use the keychain of the machine
    qputenv("QT_SSL_USE_TEMPORARY_KEYCHAIN", "1");
    QGuiApplication app(argc, argv);

    if (argc == 2 && !strcmp(argv[1], "--hold-lock")) {
        return holdLock();
    }
#ifndef Q_OS_WIN32
    if (argc == 3 && !strcmp(argv[1], "--has-open")) {
        return hasOpen(argv[2]);
    }
#endif
    if (argc == 3 && !strcmp(argv[1], "--open-window")) {
        return openWindow(atoi(argv[2]));
    }
    if (argc == 3 && !strcmp(argv[1], "--print-launch")) {
        return printLaunch(argv[2]);
    }
    if (argc == 3 && !strcmp(argv[1], "--use-tls")) {
        return useTls(argv[2]);
    }
    if (argc == 2 && !strcmp(argv[1], "--print-attempt")) {
        return printAttempt();
    }

    if (usesClipboard) {
        return useClipboard(app);
    }

    int failures = 0;
    for (TestFactory create : testFactories()) {
        std::unique_ptr<QObject> test(create());
        failures += QTest::qExec(test.get(), argc, argv);
    }
    return failures == 0 ? 0 : 1; // not the count: exit codes wrap at 256
}
