#include "runner.h"
#include "remote_ultra/hostlock.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>

#include <memory>
#include <vector>

class TestHostLock : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void cleanupTestCase()
    {
        QStandardPaths::setTestModeEnabled(false);
    }

    void secondHolderIsRefused()
    {
        HostLock first("host", HostLock::Purpose::Window, 1);
        HostLock second("host", HostLock::Purpose::Window, 1);

        QVERIFY(first.tryLock());
        QVERIFY(!second.tryLock());
        QVERIFY(!second.isLocked());
    }

    void unlockHandsOver()
    {
        HostLock first("host", HostLock::Purpose::Window, 1);
        HostLock second("host", HostLock::Purpose::Window, 1);

        QVERIFY(first.tryLock());
        first.unlock();
        QVERIFY(second.tryLock());
        QVERIFY(!first.tryLock());
    }

    void destructionHandsOver()
    {
        HostLock second("host", HostLock::Purpose::Launch);
        {
            HostLock first("host", HostLock::Purpose::Launch);
            QVERIFY(first.tryLock());
        }
        QVERIFY(second.tryLock());
    }

    void deathOfTheProcessHandsOver()
    {
        QProcess holder;
        holder.start(QCoreApplication::applicationFilePath(), { "--hold-lock" }); // see main.cpp
        QVERIFY(holder.waitForReadyRead());
        HostLock lock("killed", HostLock::Purpose::Launch);
        const bool lockedWhileAlive = lock.tryLock();

        holder.kill();
        QVERIFY(holder.waitForFinished());

        QVERIFY(!lockedWhileAlive);
        QVERIFY(lock.tryLock());
    }

    void fileOfADeadProcessWhoseIdIsInUseAgainIsNotHeld()
    {
        QFile file(hostFilePath("reused", "0-0") + ".lock");
        const QByteArray content = lockFileOfThisProcess(file.fileName());
        QVERIFY(!content.isEmpty());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
        file.close();

        HostLock lock("reused", HostLock::Purpose::Launch);
        QVERIFY(lock.tryLock());
    }

#ifndef Q_OS_WIN32
    // It would hold the lock on, once its parent has crashed
    void childDoesNotInheritTheLock()
    {
        HostLock lock("inherited", HostLock::Purpose::Launch);
        QVERIFY(lock.tryLock());

        QProcess child;
        child.start(QCoreApplication::applicationFilePath(),
                    { "--has-open", hostFilePath("inherited", "0-0") + ".lock" }); // see main.cpp
        QVERIFY(child.waitForFinished());
        QCOMPARE(child.readAllStandardOutput().trimmed(), QByteArray("no"));
    }
#endif

    void onlyTheFirstWindowThatOpensIsFirst()
    {
        HostLock one("opening", HostLock::Purpose::Window, 1);
        HostLock two("opening", HostLock::Purpose::Window, 2);

        const WindowOpening first("opening", one, { 2, 3 }, 0);
        const WindowOpening second("opening", two, { 1, 3 }, 0);
        QVERIFY(first.locked && first.first);
        QVERIFY(second.locked && !second.first);

        one.unlock();
        two.unlock();
        const WindowOpening again("opening", two, { 1, 3 }, 0);
        QVERIFY(again.first);
    }

    void secondWindowOfTheSameAppIsNotFirst()
    {
        HostLock one("same", HostLock::Purpose::Window, 1);
        HostLock two("same", HostLock::Purpose::Window, 1);
        QVERIFY(one.tryLock());

        const WindowOpening opening("same", two, {}, 0);
        QVERIFY(!opening.locked);
        QVERIFY(!opening.first);
    }

    // Several processes that open windows of one host at once
    void oneOfTheProcessesThatOpenTogetherIsFirst()
    {
        std::vector<std::unique_ptr<QProcess>> windows;
        for (int id = 1; id <= 3; id++) {
            windows.push_back(std::make_unique<QProcess>());
            windows.back()->start(QCoreApplication::applicationFilePath(), { "--open-window", QString::number(id) }); // see main.cpp
        }
        QByteArrayList answers;
        for (const auto& window : windows) {
            QVERIFY(window->waitForReadyRead());
            answers.append(window->readLine().trimmed());
        }
        for (const auto& window : windows) {
            window->kill();
            QVERIFY(window->waitForFinished());
        }
        QCOMPARE(answers.count("first"), 1);
        QCOMPARE(answers.count("not first"), 2);
    }

    void hostsPurposesAndAppsAreIndependent()
    {
        HostLock base("host", HostLock::Purpose::Window, 1);
        HostLock otherHost("host2", HostLock::Purpose::Window, 1);
        HostLock otherPurpose("host", HostLock::Purpose::Audio, 1);
        HostLock otherApp("host", HostLock::Purpose::Window, 2);

        QVERIFY(base.tryLock());
        QVERIFY(otherHost.tryLock());
        QVERIFY(otherPurpose.tryLock());
        QVERIFY(otherApp.tryLock());
    }

    void uuidCannotLeaveTheLockDirectory()
    {
        QDir data(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
        HostLock lock("/../../escaped", HostLock::Purpose::Audio);

        QVERIFY(lock.tryLock());
        QCOMPARE(QDir(data.filePath("locks")).entryList({ "*escaped*" }, QDir::Files).size(), 1);
    }

    void unusableLockFileLetsEveryoneIn()
    {
        // Too long for a file name on every platform
        QString uuid(5000, 'a');
        HostLock first(uuid, HostLock::Purpose::Audio);
        HostLock second(uuid, HostLock::Purpose::Audio);

        QVERIFY(first.tryLock());
        QVERIFY(second.tryLock());
    }

    void onlyOneProcessPlays()
    {
        AudioTurn first("host");
        AudioTurn second("host");

        QVERIFY(first.shouldPlay(false));
        for (int i = 0; i < 2 * AudioTurn::PACKETS_PER_RETRY; i++) {
            QVERIFY(!second.shouldPlay(false));
        }
        QVERIFY(first.shouldPlay(false));
    }

    void soundMovesWhenTheOwnerCloses()
    {
        AudioTurn second("host");
        {
            AudioTurn first("host");
            QVERIFY(first.shouldPlay(false));
            QVERIFY(!second.shouldPlay(false));
        }
        for (int i = 1; i < AudioTurn::PACKETS_PER_RETRY; i++) {
            QVERIFY(!second.shouldPlay(false));
        }
        QVERIFY(second.shouldPlay(false));
    }

    void mutedOwnerLetsAnotherPlay()
    {
        AudioTurn first("host");
        AudioTurn second("host");

        QVERIFY(first.shouldPlay(false));
        QVERIFY(!first.shouldPlay(true));
        QVERIFY(second.shouldPlay(false));
    }

    void unmutedProcessRetriesAtOnce()
    {
        AudioTurn first("host");
        AudioTurn second("host");

        QVERIFY(first.shouldPlay(false));
        QVERIFY(!second.shouldPlay(false));
        QVERIFY(!second.shouldPlay(true));
        QVERIFY(!first.shouldPlay(true));
        QVERIFY(second.shouldPlay(false));
    }
};

REGISTER_TEST(TestHostLock)
#include "tst_hostlock.moc"
