#include "runner.h"
#include "remote_ultra/brand.h"
#include "remote_ultra/hostlock.h"
#include "remote_ultra/settingsimport.h"

#include <QDataStream>
#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

static const QString STOCK_FOLDER = STOCK_ORGANIZATION;

using Values = QSettings::SettingsMap;

// Every state of the settings on disk, for the test that interrupts the copy
static QList<Values> s_Written;
static bool s_DiskFull = false;

static bool readValues(QIODevice& device, Values& values)
{
    QDataStream stream(&device);
    stream >> values;
    return stream.status() == QDataStream::Ok;
}

static bool writeValues(QIODevice& device, const Values& values)
{
    if (s_DiskFull) {
        return false;
    }
    s_Written.append(values);
    QDataStream stream(&device);
    stream << values;
    return stream.status() == QDataStream::Ok;
}

class TestSettingsImport : public QObject
{
    Q_OBJECT

    QTemporaryDir m_Dir;
    QString m_Name;
    QSettings::Format m_States = QSettings::InvalidFormat;

    static void fill(QSettings& settings)
    {
        settings.setValue("certificate", QByteArray("-----BEGIN CERTIFICATE-----\nabc\n"));
        settings.setValue("key", QByteArray("\0\x01\xff key\n", 8));
        settings.setValue("uniqueid", "0123456789abcdef");
        settings.setValue("width", 2560);
        settings.setValue("mdns", false);
        settings.beginWriteArray("hosts");
        for (int i = 0; i < 2; i++) {
            settings.setArrayIndex(i);
            settings.setValue("hostname", QString::fromUtf8("Sótão %1").arg(i));
            settings.setValue("srvcert", QByteArray("cert"));
            settings.setValue("apps/1/name", "Desktop");
        }
        settings.endArray();
        settings.setValue("remote-ultra-windows/a%2Fb/7/geometry", QRect(-10, 20, 300, 200));
    }

    static Values values(const QSettings& settings)
    {
        Values values;
        for (const QString& key : settings.allKeys()) {
            // Qt gives a number back as text or not, depending on whether it read the file again
            const QVariant value = settings.value(key);
            values[key] = value.typeId() != QMetaType::QByteArray && value.canConvert<QString>() ? value.toString() : value;
        }
        return values;
    }

    static QByteArray contents(const QString& path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    // A portable copy of the app, whose settings are in `folder`
    void usePortableFolder(const QString& folder)
    {
        QVERIFY(QDir(m_Dir.path()).mkpath(folder));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_Dir.filePath(folder));
    }

    QString stockFile(const QString& folder) const
    {
        return m_Dir.filePath(folder + '/' + STOCK_FOLDER + "/Moonlight.ini");
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_Dir.isValid());
        m_States = QSettings::registerFormat("states", readValues, writeValues);
        QVERIFY(m_States != QSettings::InvalidFormat);
        m_Name = QCoreApplication::applicationName();
        QStandardPaths::setTestModeEnabled(true); // for the lock file
        QSettings::setDefaultFormat(QSettings::IniFormat);
        Brand::setApplicationNames();
    }

    void cleanupTestCase()
    {
        QStandardPaths::setTestModeEnabled(false);
        QCoreApplication::setOrganizationName(QString());
        QCoreApplication::setOrganizationDomain(QString());
        QCoreApplication::setApplicationName(m_Name);
    }

    void emptySettingsAreFilledFromStock()
    {
        usePortableFolder("empty");
        Values expected;
        {
            QSettings stock(stockFile("empty"), QSettings::IniFormat);
            fill(stock);
            stock.sync();
            expected = values(QSettings(stockFile("empty"), QSettings::IniFormat));
        }
        const QByteArray before = contents(stockFile("empty"));

        SettingsImport::run();

        QSettings ours;
        QVERIFY(ours.fileName() != QFileInfo(stockFile("empty")).filePath());
        QCOMPARE(values(ours), expected);
        QCOMPARE(contents(stockFile("empty")), before);
#ifdef Q_OS_UNIX
        const QFileDevice::Permissions others = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                QFileDevice::ReadOther | QFileDevice::WriteOther;
        QVERIFY(!(QFileInfo(ours.fileName()).permissions() & others));
#endif
    }

    void existingSettingsStay()
    {
        usePortableFolder("present");
        {
            QSettings stock(stockFile("present"), QSettings::IniFormat);
            fill(stock);
            QSettings().setValue("width", 1);
        }

        SettingsImport::run();

        QCOMPARE(values(QSettings()), (Values { { "width", "1" } }));
    }

    void withoutStockNothingIsWritten()
    {
        usePortableFolder("alone");

        SettingsImport::run();

        QVERIFY(QSettings().allKeys().isEmpty());
        QVERIFY(QDir(m_Dir.filePath("alone")).isEmpty());
    }

    void stuckCopyOfAnotherProcessStopsTheStart()
    {
        usePortableFolder("stuck");
        {
            QSettings stock(stockFile("stuck"), QSettings::IniFormat);
            fill(stock);
        }
        HostLock other("settings-import", HostLock::Purpose::Launch);
        QVERIFY(other.tryLock());

        QVERIFY(!SettingsImport::run(STOCK_ORGANIZATION, "Moonlight", 0));
        QVERIFY(QSettings().allKeys().isEmpty());

        other.unlock();
        QVERIFY(SettingsImport::run());
        QVERIFY(!QSettings().allKeys().isEmpty());
    }

    // The settings of an installed stock Moonlight, elsewhere, are not for a portable copy
    void portableCopyLooksOnlyInItsOwnFolder()
    {
        usePortableFolder("installed");
        {
            QSettings stock(stockFile("installed"), QSettings::IniFormat);
            fill(stock);
        }
        usePortableFolder("portable");

        SettingsImport::run();

        QVERIFY(QSettings().allKeys().isEmpty());
    }

    void interruptedCopyStartsAgain()
    {
        const QSettings::Format format = m_States;
        QSettings stock(m_Dir.filePath("stock.states"), format);
        fill(stock);
        stock.sync();
        const Values complete = values(stock);

        s_Written.clear();
        {
            QSettings ours(m_Dir.filePath("ours.states"), format);
            SettingsImport::copy(stock, ours);
            QCOMPARE(values(ours), complete);
        }

        // Killed after each write, and in the middle of the one with the values, which the Windows registry allows
        QList<Values> states = s_Written;
        QVERIFY(states.size() >= 2);
        Values half = states.first();
        half["width"] = 2560;
        half["left/over"] = 1;
        states.append(half);
        for (int i = 0; i < states.size(); i++) {
            const QString path = m_Dir.filePath(QString("killed%1.states").arg(i));
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly) && writeValues(file, states.at(i)));
            file.close();

            QSettings ours(path, format);
            SettingsImport::copy(stock, ours);
            QCOMPARE(values(ours), complete);
        }
    }

    // The app goes on with the copy in memory. Once the disk has room, all of it is saved with what the user added
    void failedCopyDoesNotWipeWhatFollows()
    {
        QSettings::setPath(m_States, QSettings::UserScope, m_Dir.filePath("full"));
        QSettings::setDefaultFormat(m_States);
        const auto restore = qScopeGuard([] {
            s_DiskFull = false;
            QSettings::setDefaultFormat(QSettings::IniFormat);
        });
        QSettings stock(m_States, QSettings::UserScope, STOCK_FOLDER, "Moonlight");
        fill(stock);
        stock.sync();

        s_DiskFull = true;
        SettingsImport::run();
        s_DiskFull = false;
        QSettings().setValue("later", "pairing"); // each part of the app opens the settings anew
        SettingsImport::run();

        Values expected = values(stock);
        expected["later"] = "pairing";
        QCOMPARE(values(QSettings()), expected);
        QCOMPARE(s_Written.last().size(), expected.size());
    }

    // Also the only check that the system does not call settings that don't exist yet unreadable
    void nativeSettingsAreImportedAtTheFirstStart()
    {
        const QString run = QString::number(QCoreApplication::applicationPid()); // another one may be testing too
        const auto restore = qScopeGuard([] {
            QSettings::setDefaultFormat(QSettings::IniFormat);
            Brand::setApplicationNames();
        });
        QSettings::setDefaultFormat(QSettings::NativeFormat);
        QCoreApplication::setOrganizationName("remote-ultra-tests");
        QCoreApplication::setOrganizationDomain("remote-ultra-tests");
        QCoreApplication::setApplicationName("first-start-" + run);
        QSettings stock("remote-ultra-tests", "first-start-stock-" + run);
        stock.setFallbacksEnabled(false);
        fill(stock);
        stock.sync();

        SettingsImport::run("remote-ultra-tests", "first-start-stock-" + run);

        QSettings ours;
        ours.setFallbacksEnabled(false);
        const Values expected = values(stock);
        const Values copied = values(ours);
        stock.clear();
        ours.clear();
        QVERIFY(expected.size() > 10);
        QCOMPARE(copied, expected);
    }

    // The registry and the preferences of macOS store the values in their own way
    void nativeSettingsAreCopiedUnchanged()
    {
        const QString run = QString::number(QCoreApplication::applicationPid()); // another one may be testing too
        QSettings stock(QSettings::NativeFormat, QSettings::UserScope, "remote-ultra-tests", "import-from-" + run);
        QSettings ours(QSettings::NativeFormat, QSettings::UserScope, "remote-ultra-tests", "import-to-" + run);
        for (QSettings* settings : { &stock, &ours }) {
            settings->setFallbacksEnabled(false);
            settings->clear();
        }
        fill(stock);
        stock.sync();

        SettingsImport::copy(stock, ours);

        const Values expected = values(stock);
        const Values copied = values(ours);
        stock.clear();
        ours.clear();
        QVERIFY(expected.size() > 10);
        QCOMPARE(copied, expected);
        QCOMPARE(copied["key"].toByteArray(), QByteArray("\0\x01\xff key\n", 8));
    }
};

REGISTER_TEST(TestSettingsImport)
#include "tst_settingsimport.moc"
