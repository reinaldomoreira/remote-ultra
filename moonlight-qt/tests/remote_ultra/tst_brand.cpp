#include "runner.h"
#include "remote_ultra/brand.h"

#include <QDir>
#include <QSettings>
#include <QXmlStreamReader>

class TestBrand : public QObject
{
    Q_OBJECT

private slots:
#ifdef Q_OS_WIN32
    void installerWritesWhereTheSettingsAreRead()
    {
        const QString organization = QCoreApplication::organizationName();
        const QString domain = QCoreApplication::organizationDomain();
        const QString name = QCoreApplication::applicationName();
        Brand::setApplicationNames();
        const QSettings machine(QSettings::NativeFormat, QSettings::SystemScope,
                                QCoreApplication::organizationName(), QCoreApplication::applicationName());
        QCoreApplication::setOrganizationName(organization);
        QCoreApplication::setOrganizationDomain(domain);
        QCoreApplication::setApplicationName(name);

        // As in packaging/windows/App.wxs
        QCOMPARE(machine.fileName(), "\\HKEY_LOCAL_MACHINE\\Software\\" + Brand::value("name") + "\\" + Brand::value("name"));
    }
#endif

    void englishTextGetsOurName()
    {
        BrandTranslator translator;
        QVERIFY(translator.load(":/languages/qml_en"));

        QCOMPARE(translator.translate("SettingsView", "You must restart Moonlight for this change to take effect"),
                 "You must restart " + Brand::value("name") + " for this change to take effect");
        QCOMPARE(translator.translate("PcView", "Click its icon in Sunshine's tray menu"),
                 "Click its icon in " + Brand::value("name") + "'s tray menu");
    }

    void portugueseTextGetsOurName()
    {
        BrandTranslator translator;
        QVERIFY(translator.load(":/languages/qml_pt_BR"));

        QCOMPARE(translator.translate("QObject",
                                      "Computer %1 has not been paired. Please open Moonlight to pair before streaming."),
                 QString::fromUtf8("O computador %1 não foi emparelhado. Por favor, abra o ") + Brand::value("name") +
                 " para emparelhar antes de transmitir.");
    }

    void caseEndingGoesWithTheOldName()
    {
        BrandTranslator translator;
        QVERIFY(translator.load(":/languages/qml_cs"));

        QCOMPARE(translator.translate("SettingsView", "Mutes Moonlight's audio when you Alt+Tab out of the stream or click on a different window."),
                 QString::fromUtf8("Vypne zvuk ") + Brand::value("name") +
                 QString::fromUtf8(", když se přepnete ze streamování pomocí Alt+Tab nebo kliknete na jiné okno."));
    }

    void textWithoutSpacesStays()
    {
        QCOMPARE(Brand::rename(QString::fromUtf8("Moonlightは、Sunshineの")),
                 Brand::value("name") + QString::fromUtf8("は、") + Brand::value("name") + QString::fromUtf8("の"));
    }

    void textAboutTheMoonlightProjectKeepsItsName_data()
    {
        QTest::addColumn<QString>("source");

        QTest::newRow("tool") << "If you are trying to stream over the Internet, install the Moonlight Internet Hosting Tool on your gaming PC and run the included Internet Streaming Tester to check your gaming PC's Internet connection.";
        QTest::newRow("servers") << "The network test could not be performed because none of Moonlight's connection testing servers were reachable from this PC. Check your Internet connection or try again later.";
        QTest::newRow("help") << "An attached gamepad has no mapping and won't be usable. Visit the Moonlight help to resolve this.";
    }

    void textAboutTheMoonlightProjectKeepsItsName()
    {
        QFETCH(QString, source);
        BrandTranslator translator;
        QVERIFY(translator.load(":/languages/qml_en"));

        QCOMPARE(translator.translate("PcView", qPrintable(source)), QString());
    }

    void otherTextIsNotTouched()
    {
        BrandTranslator translator;
        QVERIFY(translator.load(":/languages/qml_en"));

        QCOMPARE(translator.translate("main", "Settings"), QString());
    }

    void installedTranslatorIsAskedWithoutATranslation()
    {
        BrandTranslator translator;
        QVERIFY(translator.load(":/languages/qml_en"));
        QVERIFY(QCoreApplication::installTranslator(&translator));

        const QString text = QCoreApplication::translate("main", "Update available for Moonlight: Version %1");
        QCoreApplication::removeTranslator(&translator);
        QCOMPARE(text, "Update available for " + Brand::value("name") + ": Version %1");
    }

    void noLanguageKeepsAnOldName_data()
    {
        QTest::addColumn<QString>("file");

        const QStringList files = QDir(":/languages").entryList({ "*.ts" });
        QVERIFY(files.size() >= 30);
        for (const QString& file : files) {
            QTest::newRow(qPrintable(file)) << ":/languages/" + file.chopped(3);
        }
    }

    void noLanguageKeepsAnOldName()
    {
        QFETCH(QString, file);
        BrandTranslator translator;
        QVERIFY(translator.load(file));
        QFile ts(file + ".ts");
        QVERIFY(ts.open(QIODevice::ReadOnly));

        const QRegularExpression leftover("Moonlight|Sunshine|" + QRegularExpression::escape(Brand::value("name")) + "\\p{Latin}");
        QString context;
        int renamed = 0;
        QXmlStreamReader xml(&ts);
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement) {
                continue;
            }
            if (xml.name() == QLatin1String("name")) {
                context = xml.readElementText();
            }
            else if (xml.name() == QLatin1String("source")) {
                const QString source = xml.readElementText();
                if (source.contains(QRegularExpression("Moonlight (Internet|help)|Moonlight's connection")) ||
                        !source.contains(QRegularExpression("Moonlight|Sunshine"))) {
                    continue;
                }
                const QString text = translator.translate(qPrintable(context), source.toUtf8().constData());
                QVERIFY2(!text.isEmpty() && !text.contains(leftover), qPrintable(text));
                renamed++;
            }
        }
        QVERIFY(!xml.hasError());
        QVERIFY(renamed > 0);
    }
};

REGISTER_TEST(TestBrand)
#include "tst_brand.moc"
