#include "runner.h"

#include "remote_ultra/settingsfile.h"

#include <QFileInfo>
#include <QTemporaryDir>

class TestSettingsFile : public QObject
{
    Q_OBJECT

private slots:
    void onlyTheOwnerReadsTheSettings_data()
    {
        QTest::addColumn<bool>("exists");
        QTest::newRow("new, in a new folder") << false;
        QTest::newRow("already there") << true;
    }

    void onlyTheOwnerReadsTheSettings()
    {
#ifndef Q_OS_UNIX
        QSKIP("The settings are in the registry");
#endif
        QFETCH(bool, exists);
        const QFileDevice::Permissions owner = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
        const QFileDevice::Permissions others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
        QTemporaryDir directory;
        const QString path = directory.filePath("Moonlight/Moonlight.conf");
        if (exists) {
            QSettings before(path, QSettings::IniFormat);
            before.setValue("hosts", 1);
            before.sync();
            QVERIFY(QFile::setPermissions(path, owner | QFileDevice::ReadGroup | QFileDevice::ReadOther));
        }

        {
            QSettings settings(path, QSettings::IniFormat);
            SettingsFile::limitToOwner(settings);
            QVERIFY(!(QFileInfo(path).permissions() & others)); // before the key is in it
            settings.setValue("key", "secret");
        }

        QVERIFY(!(QFileInfo(path).permissions() & others));
        QSettings after(path, QSettings::IniFormat);
        QCOMPARE(after.value("key").toString(), QString("secret"));
        QCOMPARE(after.value("hosts").toInt(), exists ? 1 : 0);
    }
};

REGISTER_TEST(TestSettingsFile)
#include "tst_settingsfile.moc"
