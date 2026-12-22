#include "runner.h"
#include "remote_ultra/hostlock.h"
#include "remote_ultra/reconnect.h"

#include <QGuiApplication>
#include <QStandardPaths>

#include <memory>

#include <stdio.h>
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

// The process that TestReconnect starts
static int printAttempt()
{
    const auto& attempt = Reconnect::currentAttempt();
    puts(attempt ? qPrintable(QString::number(attempt->fullBitrateKbps)) : "none");
    puts(qEnvironmentVariableIsSet(Reconnect::ENVIRONMENT_VARIABLE) ? "inherited" : "cleared");
    return 0;
}

int main(int argc, char* argv[])
{
    // Never touch the real screen or clipboard of the machine that runs the tests
    qputenv("QT_QPA_PLATFORM", "offscreen");
    // Without a console, as in CI, Qt on Windows would send the results to the debugger
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    QGuiApplication app(argc, argv);

    if (argc == 2 && !strcmp(argv[1], "--hold-lock")) {
        return holdLock();
    }
    if (argc == 2 && !strcmp(argv[1], "--print-attempt")) {
        return printAttempt();
    }

    int failures = 0;
    for (TestFactory create : testFactories()) {
        std::unique_ptr<QObject> test(create());
        failures += QTest::qExec(test.get(), argc, argv);
    }
    return failures == 0 ? 0 : 1; // not the count: exit codes wrap at 256
}
