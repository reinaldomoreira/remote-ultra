// The client's account without its windows: the same classes, connected as the app connects them, and the settings of the
// portable client in the current folder. Reads one JSON array per line, a method of Account and its texts, or `poll` to look
// for the computers as the list of computers does, and writes one object per line: `state` whenever anything changes, `finished` with the code of a method, `sheet` with words and code.
// It ends with its input.
#include "backend/computermanager.h"
#include "backend/identitymanager.h"
#include "path.h"
#include "remote_ultra/account.h"
#include "remote_ultra/brand.h"
#include "settings/streamingpreferences.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlEngine>
#include <QSettings>
#include <QSocketNotifier>
#include <QtQml>

#include <stdio.h>
#include <unistd.h>

static void say(const QJsonObject& event)
{
    puts(QJsonDocument(event).toJson(QJsonDocument::Compact).constData());
    fflush(stdout);
}

static QJsonArray describe(const QVector<QSharedPointer<NvComputer>>& computers)
{
    QJsonArray all;
    for (const auto& computer : computers) {
        QReadLocker lock(&computer->lock);
        all.append(QJsonObject {
            { "id", computer->uuid },
            { "name", computer->name },
            { "state", computer->state == NvComputer::CS_ONLINE ? "online" : computer->state == NvComputer::CS_OFFLINE ? "offline" : "unknown" },
            { "paired", computer->pairState == NvComputer::PS_PAIRED },
            { "certificate", QString::fromLatin1(computer->serverCert.digest(QCryptographicHash::Sha256).toHex()) },
        });
    }
    return all;
}

int main(int argc, char* argv[])
{
    if (!QFile::exists("portable.dat")) {
        qFatal("Start it in the folder of a portable client, whose settings it changes");
    }
    Brand::setApplicationNames();
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir::currentPath());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, QDir::currentPath());
    Path::initialize(true);

    QCoreApplication app(argc, argv);
    qRegisterMetaType<QSharedPointer<NvComputer>>("QSharedPointer<NvComputer>");
    qmlRegisterSingletonType<ComputerManager>("ComputerManager", 1, 0, "ComputerManager", [](QQmlEngine* engine, QJSEngine*) -> QObject* {
        return new ComputerManager(StreamingPreferences::get(engine));
    });
    Account::registerType();
    IdentityManager::get();

    QQmlEngine engine;
    const auto computers = engine.singletonInstance<ComputerManager*>(qmlTypeId("ComputerManager", 1, 0, "ComputerManager"));
    const auto account = engine.singletonInstance<Account*>(qmlTypeId("Account", 1, 0, "Account"));

    const auto sayState = [=]() {
        say({ { "state", QJsonObject {
            { "account", account->state() },
            { "join", QJsonObject::fromVariantMap(account->join()) },
            { "devices", QJsonArray::fromVariantList(account->devices()) },
            { "unconfirmed", QJsonArray::fromVariantList(account->unconfirmed()) },
            { "computers", describe(computers->getComputers()) },
        } } });
    };
    QObject::connect(account, &Account::changed, &app, sayState);
    QObject::connect(computers, &ComputerManager::computerStateChanged, &app, sayState);
    QObject::connect(account, &Account::finished, &app, [](const QString& code) { say({ { "finished", code } }); });
    QObject::connect(account, &Account::sheetMade, &app, [](const QString& words, const QString& code) {
        say({ { "sheet", QJsonObject { { "words", words }, { "code", code } } } });
    });
    sayState();

    using Texts = const QStringList&;
    const QHash<QString, std::function<void(Texts)>> methods {
        { "poll", [=](Texts) { computers->startPolling(); } },
        { "refresh", [=](Texts) { account->refresh(); } },
        { "create", [=](Texts) { account->create(); } },
        { "showCode", [=](Texts) { account->showCode(); } },
        { "approve", [=](Texts texts) { account->approve(texts.value(0)); } },
        { "enterCode", [=](Texts texts) { account->enterCode(texts.value(0)); } },
        { "confirmDigits", [=](Texts) { account->confirmDigits(); } },
        { "recover", [=](Texts texts) { account->recover(texts.value(0), texts.value(1)); } },
        { "remove", [=](Texts texts) { account->remove(texts.value(0), texts.value(1)); } },
    };
    QByteArray input;
    QSocketNotifier notifier(STDIN_FILENO, QSocketNotifier::Read);
    QObject::connect(&notifier, &QSocketNotifier::activated, &app, [&]() {
        char bytes[4096];
        const auto size = read(STDIN_FILENO, bytes, sizeof(bytes));
        if (size <= 0) {
            notifier.setEnabled(false);
            QCoreApplication::quit();
            return;
        }
        input.append(bytes, size);
        for (auto end = input.indexOf('\n'); end >= 0; end = input.indexOf('\n')) {
            QStringList texts = QJsonDocument::fromJson(input.left(end)).toVariant().toStringList();
            input = input.mid(end + 1);
            const QString name = texts.isEmpty() ? QString() : texts.takeFirst();
            if (!methods.contains(name)) {
                qFatal("There is no method '%s'", qPrintable(name));
            }
            methods[name](texts);
        }
    });
    return app.exec();
}
