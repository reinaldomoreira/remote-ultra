#include "runner.h"
#include "remote_ultra/brand.h"
#include "remote_ultra/streamtext.h"

#include <QDir>
#include <QDirIterator>
#include <QRawFont>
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

    // Upstream's file or ours has it. Add what is missing to app/remote_ultra/qml_pt_BR.ts and run lrelease on it.
    void everyTextHasPortuguese()
    {
        // Not BrandTranslator: it answers in English for a text that names the product
        QTranslator upstream, own;
        QVERIFY(upstream.load(":/languages/qml_pt_BR"));
        QVERIFY(own.load(":/remote_ultra/qml_pt_BR"));

        static const QRegularExpression comment("^\\s*//.*$", QRegularExpression::MultilineOption);
        // Not raw strings: moc then loses the class
        static const QRegularExpression call("(?:(\\w+)::)?\\b(qsTr|tr|translate|qsTranslate|QT_TRANSLATE_NOOP)\\(\\s*(?:\"(\\w+)\",\\s*)?(\"(?:[^\"\\\\]|\\\\.)*\"(?:\\s*\\+?\\s*\"(?:[^\"\\\\]|\\\\.)*\")*)");
        static const QRegularExpression method("^(?:(?:\\w[^;=\\n]*?\\b)?(\\w+)::~?\\w+\\(|class (\\w+)[^;\\n]*$)",
                                               QRegularExpression::MultilineOption);
        static const QRegularExpression join("\"\\s*\\+?\\s*\"");

        QStringList missing;
        int found = 0;
        QDirIterator files(APP_DIR, { "*.qml", "*.cpp", "*.h", "*.mm" }, QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QString code = QString::fromUtf8(file.readAll()).remove(comment);
            auto calls = call.globalMatch(code);
            while (calls.hasNext()) {
                const auto match = calls.next();
                QString context = match.captured(3); // given to translate(), else the file in QML and the class in C++
                if (context.isEmpty() && file.fileName().endsWith(".qml")) {
                    context = QFileInfo(file).baseName();
                }
                else if (context.isEmpty()) {
                    context = match.captured(1);
                }
                if (context.isEmpty()) {
                    auto methods = method.globalMatch(code.left(match.capturedStart()));
                    while (methods.hasNext()) {
                        const auto last = methods.next();
                        context = last.captured(1) + last.captured(2); // only one of them matched
                    }
                }

                QString text = match.captured(4).remove(join);
                text = text.mid(1, text.size() - 2).replace("\\n", "\n").replace("\\\"", "\"");
                found++;
                const QByteArray source = text.toUtf8();
                if (own.translate(qPrintable(context), source.constData()).isEmpty() &&
                        upstream.translate(qPrintable(context), source.constData()).isEmpty()) {
                    missing << context + ": " + text;
                }
            }
        }
        QVERIFY(found > 300);
        QVERIFY2(missing.isEmpty(), qPrintable(missing.join('\n')));
    }

    // everyTextHasPortuguese() can't see a text that never goes through StreamText. Finds those of two words or more.
    void everyTextOverTheStreamGoesThroughStreamText()
    {
        static const QRegularExpression comment("^\\s*//.*$", QRegularExpression::MultilineOption);
        static const QRegularExpression notShown("\\b(SDL_Log\\w*|qWarning|qInfo|attemptFailed)\\([^;]*;");
        static const QRegularExpression translated("\\b(tr|QT_TRANSLATE_NOOP)\\([^)]*?\"([^\"\\\\]|\\\\.)*\"\\)");
        static const QRegularExpression words("\"(?:\\\\n|[ (%\\d])*[A-Za-z][^\"\\n]* [a-z][^\"\\n]*\"");

        QStringList left;
        QDirIterator files(APP_DIR "/remote_ultra", { "clipboard*", "file*", "menu*", "microphone*", "session_hooks*" }, QDir::Files);
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QString code = QString::fromUtf8(file.readAll()).remove(comment).remove(notShown).remove(translated);
            auto texts = words.globalMatch(code);
            while (texts.hasNext()) {
                left << texts.next().captured();
            }
        }
        QCOMPARE(left, QStringList("\"text/plain; charset=utf-8\""));
    }

    // The client shows them over the stream. By their form: whole sentences.
    void everyMicrophoneAnswerOfTheHostHasPortuguese()
    {
        QTranslator own;
        QVERIFY(own.load(":/remote_ultra/qml_pt_BR"));

        static const QRegularExpression answer("\"([A-Z][^\"]+\\.)\"");
        QStringList missing;
        int found = 0;
        QDirIterator files(APP_DIR "/../../sunshine/src/remote_ultra", { "microphone*.cpp", "microphone*.mm" }, QDir::Files,
                           QDirIterator::Subdirectories);
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            auto answers = answer.globalMatch(QString::fromUtf8(file.readAll()));
            while (answers.hasNext()) {
                const QString text = answers.next().captured(1);
                found++;
                if (own.translate("StreamText", qPrintable(text)).isEmpty()) {
                    missing << text;
                }
            }
        }
        QVERIFY(found >= 14);
        QVERIFY2(missing.isEmpty(), qPrintable(missing.join('\n')));
    }

    // A letter that it lacks would be an empty box over the stream
    void overlayFontHasEveryLetter()
    {
        const QRawFont font(QString(":/data/bedstead.otf"), 36);
        QVERIFY(font.isValid());

        for (ushort c = ' '; c <= 0xFF; c++) {
            const QChar letter(c); // what FileRules::displayName() lets through
            if (c <= '~' || (c > 0xA0 && c != QChar::SoftHyphen)) {
                QVERIFY2(font.supportsCharacter(letter), qPrintable(letter));
            }
        }

        QFile ts(APP_DIR "/remote_ultra/qml_pt_BR.ts");
        QVERIFY(ts.open(QIODevice::ReadOnly));
        QString context;
        int found = 0;
        QXmlStreamReader xml(&ts);
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement) {
                continue;
            }
            if (xml.name() == QLatin1String("name")) {
                context = xml.readElementText();
            }
            else if (context == "StreamText" && xml.name() == QLatin1String("translation")) {
                const QString text = xml.readElementText();
                found++;
                for (const QChar c : text) {
                    QVERIFY2(c == '\n' || font.supportsCharacter(c), qPrintable(text));
                }
            }
        }
        QVERIFY(!xml.hasError());
        QVERIFY(found > 80);
    }

    void overlayTextsAreTranslated()
    {
        BrandTranslator translator;
        QVERIFY(translator.load(":/languages/qml_pt_BR"));
        QVERIFY(QCoreApplication::installTranslator(&translator));

        const QString text = StreamText::tr("Quality");
        QCoreApplication::removeTranslator(&translator);
        QCOMPARE(text, "Qualidade");
    }

    void ourPortugueseIsCompiledAndKeepsThePlaceholders()
    {
        QTranslator compiled;
        QVERIFY(compiled.load(":/remote_ultra/qml_pt_BR"));
        QFile ts(APP_DIR "/remote_ultra/qml_pt_BR.ts");
        QVERIFY(ts.open(QIODevice::ReadOnly));

        const auto placeholders = [](const QString& text) {
            static const QRegularExpression placeholder("%\\d");
            QStringList list;
            auto matches = placeholder.globalMatch(text);
            while (matches.hasNext()) {
                list << matches.next().captured();
            }
            list.sort();
            return list;
        };

        QString context, source;
        QXmlStreamReader xml(&ts);
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement) {
                continue;
            }
            if (xml.name() == QLatin1String("name")) {
                context = xml.readElementText();
            }
            else if (xml.name() == QLatin1String("source")) {
                source = xml.readElementText();
            }
            else if (xml.name() == QLatin1String("translation")) {
                const QString translation = xml.readElementText();
                QCOMPARE(compiled.translate(qPrintable(context), source.toUtf8().constData()), translation);
                QCOMPARE(placeholders(translation), placeholders(source));
            }
        }
        QVERIFY(!xml.hasError());
        QVERIFY(!source.isEmpty());
    }
};

REGISTER_TEST(TestBrand)
#include "tst_brand.moc"
