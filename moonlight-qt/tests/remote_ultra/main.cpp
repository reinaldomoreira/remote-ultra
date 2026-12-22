#include "runner.h"

#include <QGuiApplication>

#include <memory>

int main(int argc, char* argv[])
{
    // Never touch the real screen or clipboard of the machine that runs the tests
    qputenv("QT_QPA_PLATFORM", "offscreen");
    // Without a console, as in CI, Qt on Windows would send the results to the debugger
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    QGuiApplication app(argc, argv);

    int failures = 0;
    for (TestFactory create : testFactories()) {
        std::unique_ptr<QObject> test(create());
        failures += QTest::qExec(test.get(), argc, argv);
    }
    return failures == 0 ? 0 : 1; // not the count: exit codes wrap at 256
}
