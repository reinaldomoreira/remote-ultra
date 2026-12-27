#pragma once

#include <QFile>
#include <QList>
#include <QLockFile>
#include <QtTest>

using TestFactory = QObject* (*)();

inline QList<TestFactory>& testFactories()
{
    static QList<TestFactory> factories;
    return factories;
}

// What a crash leaves of a QLockFile, once another process, here this one, has the id of the crashed one
inline QByteArray lockFileOfThisProcess(const QString& path)
{
    QLockFile lock(path);
    QFile file(path);
    return lock.tryLock(0) && file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// In place of QTEST_MAIN, so that all the tst_*.cpp files share one executable.
#define REGISTER_TEST(Class) \
    static const bool registered##Class = [] { \
        testFactories().append([]() -> QObject* { return new Class; }); \
        return true; \
    }();
