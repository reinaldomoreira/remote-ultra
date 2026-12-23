#pragma once

#include <QList>
#include <QtTest>

using TestFactory = QObject* (*)();

inline QList<TestFactory>& testFactories()
{
    static QList<TestFactory> factories;
    return factories;
}

// In place of QTEST_MAIN, so that all the tst_*.cpp files share one executable.
#define REGISTER_TEST(Class) \
    static const bool registered##Class = [] { \
        testFactories().append([]() -> QObject* { return new Class; }); \
        return true; \
    }();
