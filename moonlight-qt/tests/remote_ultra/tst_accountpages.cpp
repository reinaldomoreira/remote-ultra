// The pages of the account in the app's own window, offscreen, with FakeAccount.qml in place of Account
#include "accountvectors.h"
#include "runner.h"
#include "remote_ultra/account.h"
#include "remote_ultra/brand.h"
#include "remote_ultra/invite.h"
#include "remote_ultra/thiscomputer.h"
#include "settings/streamingpreferences.h"

#include <QDir>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlExpression>
#include <QJSValue>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardItemModel>
#include <QTemporaryDir>

#include <memory>

namespace
{
constexpr const char* WORDS = "river candy oxygen salute jungle";
constexpr const char* LINK = "remote-ultra:invite/x"; // for the stand-in
constexpr const char* CODE = "7KQM-4XWT-9RBC-2HNP-VD5E-0123-ABCD";

std::function<QObject*(QQmlEngine*)> s_MakeAccount;

QObject* fromQml(QQmlEngine* engine, const QByteArray& code)
{
    QQmlComponent component(engine);
    component.setData("import QtQml 2.15\n" + code, QUrl());
    QObject* object = component.create();
    if (!object) {
        qFatal("%s", qPrintable(component.errorString()));
    }
    return object;
}

QObject* fakeAccount(QQmlEngine* engine)
{
    QFile file(TESTS_DIR "/FakeAccount.qml");
    if (!file.open(QIODevice::ReadOnly)) {
        qFatal("no FakeAccount.qml");
    }
    return fromQml(engine, file.readAll());
}

// A `property var` gives C++ a QJSValue for what JavaScript made
QVariantList listOf(const QVariant& value)
{
    return value.canConvert<QJSValue>() && value.metaType() == QMetaType::fromType<QJSValue>() ? value.value<QJSValue>().toVariant().toList() : value.toList();
}

QHash<QByteArray, QObject*> s_StandIns; // of the last app

void standIn(const char* name, const char* members)
{
    qmlRegisterSingletonType<QObject>(name, 1, 0, name, [name, members](QQmlEngine* engine, QJSEngine*) {
        return s_StandIns[name] = fromQml(engine, QByteArray("QtObject { ") + members + " }");
    });
}

QVariantMap device(const char* key, const char* kind, const char* name, bool self = false, bool confirmed = true)
{
    return { { "key", key }, { "kind", kind }, { "name", name }, { "self", self }, { "confirmed", confirmed }, { "code", "" }, { "otherCertificate", false } };
}

QVariantMap notice(const char* what, const char* name, const char* kind)
{
    return { { "what", what }, { "name", name }, { "kind", kind } };
}

QVariantMap question(const char* key, const char* kind, const char* name, bool added, const char* replaces)
{
    return { { "key", key }, { "kind", kind }, { "name", name }, { "added", added }, { "replaces", replaces }, { "stays", QVariant() } };
}
}

class FakeComputers : public QStandardItemModel
{
    Q_OBJECT

public:
    Q_INVOKABLE void initialize(QObject*) {}
    QHash<int, QByteArray> roleNames() const override
    {
        return { { Qt::DisplayRole, "name" }, { Qt::UserRole, "online" }, { Qt::UserRole + 1, "paired" }, { Qt::UserRole + 2, "statusUnknown" },
                 { Qt::UserRole + 3, "refusalReason" }, { Qt::UserRole + 4, "connection" }, { Qt::UserRole + 5, "wakeable" } };
    }

signals:
    void pairingCompleted(QVariant error);
    void connectionTestCompleted(int result, QString blockedPorts);
};

class FakeApps : public QStandardItemModel
{
    Q_OBJECT
    Q_PROPERTY(int monitorCount MEMBER m_MonitorCount CONSTANT)

public:
    Q_INVOKABLE void initialize(QObject*, const QString&, bool) {}
    Q_INVOKABLE int getDirectLaunchAppIndex() { return -1; }

signals:
    void computerLost();

private:
    int m_MonitorCount = 0;
};

// The app, started
class App
{
public:
    explicit App(const std::function<void(QObject* account)>& prepare = {}, const QString& language = "en")
    {
        translator.load(":/languages/qml_" + language);
        QCoreApplication::installTranslator(&translator);
        s_MakeAccount = [this, prepare](QQmlEngine* engine) {
            account = fakeAccount(engine);
            if (prepare) {
                prepare(account);
            }
            return account;
        };
        start();
    }

    explicit App(Account* real) : account(real)
    {
        s_MakeAccount = [real](QQmlEngine*) { return real; };
        start();
    }

    ~App() { QCoreApplication::removeTranslator(&translator); }

    QQuickItem* item(const QString& name) const { return find(root(), [&](QQuickItem* item) { return item->isVisible() && item->objectName() == name; }); }
    QQuickItem* root() const { return window->contentItem(); }
    QObject* sheet() const { return window->findChild<QObject*>("sheetDialog"); }
    QObject* page() const { return eval("stackView.currentItem").value<QObject*>(); }

    QVariant eval(const QString& code) const { return evalIn(window, code); }

    static QVariant evalIn(QObject* object, const QString& code)
    {
        QQmlExpression expression(qmlContext(object), object, code);
        const QVariant value = expression.evaluate();
        if (expression.hasError()) {
            QTest::qFail(qPrintable(expression.error().toString()), __FILE__, __LINE__);
        }
        return value;
    }

    void openPage()
    {
        eval("stackView.push('qrc:/gui/AccountPage.qml')");
        settle();
    }

    void settle()
    {
        QTRY_VERIFY(!eval("stackView.busy").toBool());
        // Qt.callLater() and what it causes
        for (int i = 0; i < 3; i++) {
            QCoreApplication::processEvents();
            window->grabWindow(); // the layouts take their sizes when a frame is made
        }
    }

    // As with the keyboard, or a gamepad, which sends the same keys
    void press(const char* name)
    {
        QQuickItem* button = item(name);
        QVERIFY2(button && button->isEnabled(), name);
        button->forceActiveFocus(Qt::TabFocusReason);
        key(Qt::Key_Return);
    }

    void key(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        QTest::keyClick(window, key, modifiers);
        settle();
    }

    void type(const char* name, const QString& text)
    {
        QVERIFY2(item(name), name);
        item(name)->setProperty("text", text);
    }

    QStringList calls() const { return QVariant(listOf(account->property("calls"))).toStringList(); }
    void finish(const QString& code)
    {
        QMetaObject::invokeMethod(account, "finished", Q_ARG(QString, code));
        settle();
    }
    void makeSheet(const QString& words)
    {
        QMetaObject::invokeMethod(account, "sheetMade", Q_ARG(QString, words), Q_ARG(QString, CODE));
        settle();
        QTRY_VERIFY(sheet()->property("opened").toBool());
    }

    // The text of the open message
    QString message() const
    {
        QObject* dialog = evalIn(sheet(), "messageDialog").value<QObject*>();
        return dialog->property("visible").toBool() ? dialog->property("text").toString() : QString();
    }
    void closeMessage()
    {
        QObject* dialog = evalIn(sheet(), "messageDialog").value<QObject*>();
        const QString before = message();
        QMetaObject::invokeMethod(dialog, "accept");
        QTRY_VERIFY(message() != before);
        settle();
    }

    QObject* noticeDialog() const { return window->findChild<QObject*>("noticeDialog"); }
    // The text of the open notice
    QString notice() const { return noticeDialog()->property("opened").toBool() ? evalIn(sheet(), "noticeLabel.text").toString() : QString(); }

    static QQuickItem* find(QQuickItem* from, const std::function<bool(QQuickItem*)>& fits)
    {
        if (fits(from)) {
            return from;
        }
        for (QQuickItem* child : from->childItems()) {
            if (QQuickItem* found = find(child, fits)) {
                return found;
            }
        }
        return nullptr;
    }

    BrandTranslator translator;
    QObject* account = nullptr;
    QStringList warnings; // about our pages
    QStringList all;
    QQmlApplicationEngine engine;
    QQuickWindow* window = nullptr;

private:
    void start()
    {
        engine.setOutputWarningsToStandardError(false);
        QObject::connect(&engine, &QQmlEngine::warnings, [this](const QList<QQmlError>& errors) {
            for (const QQmlError& error : errors) {
                all.append(error.toString());
                if (error.url().fileName().contains(QRegularExpression("^(Account|Invite|ThisComputer)")) || error.description().contains("Account")) {
                    warnings.append(error.toString());
                }
            }
        });
        engine.rootContext()->setContextProperty("initialView", "qrc:/gui/PcView.qml");
        engine.rootContext()->setContextProperty("isGuiLaunch", true);
        engine.load(QUrl("qrc:/gui/main.qml"));
        window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        if (!window) {
            qFatal("main.qml did not load: %s", qPrintable(all.join('\n')));
        }
        QVERIFY(QTest::qWaitForWindowActive(window));
        settle();
    }
};

class TestAccountPages : public QObject
{
    Q_OBJECT

    QTemporaryDir m_Dir;
    QString m_Name;

    static void join(App& app, const QVariantMap& join) { app.account->setProperty("join", join); }

    static void member(App& app)
    {
        QVariantMap attic = device("c", "host", "Attic", false, false);
        attic["code"] = "offline";
        attic["otherCertificate"] = true;
        app.account->setProperty("state", "member");
        app.account->setProperty("devices", QVariantList { device("a", "client", "Laptop", true), device("b", "host", "DESKTOP-OFFICE"), attic, device("d", "client", "Phone") });
        app.account->setProperty("unconfirmed", QVariantList {
            QVariantMap { { "key", "c" }, { "name", "Attic" }, { "removed", false }, { "code", "offline" } },
            QVariantMap { { "key", "e" }, { "name", "Old server" }, { "removed", true }, { "code", "no_answer" } } });
    }

    static void go(App& app, const char* step)
    {
        app.page()->setProperty("step", step);
        app.settle();
    }

    // Opens the dialog of an invitation, in this state
    static void invited(App& app, const char* state = "ready", const char* number = "")
    {
        s_StandIns["InviteOpener"]->setProperty("code", LINK);
        app.settle();
        s_StandIns["Invite"]->setProperty("name", "DESKTOP-OFFICE");
        s_StandIns["Invite"]->setProperty("reason", "Its internet provider shares one address among several customers.");
        s_StandIns["Invite"]->setProperty("number", number);
        s_StandIns["Invite"]->setProperty("state", state);
        QTRY_VERIFY(inviteDialog(app)->property("opened").toBool());
        app.settle();
    }

    static QObject* inviteDialog(const App& app) { return app.window->findChild<QObject*>("inviteDialog"); }
    static QStringList inviteCalls() { return QVariant(listOf(s_StandIns["Invite"]->property("calls"))).toStringList(); }

    static void addPc(App& app, const char* text)
    {
        app.eval("addPcDialog.open()");
        app.settle();
        app.eval(QString("editText.text = '%1'").arg(text));
        app.eval("addPcDialog.accept()");
        app.settle();
    }

    static QObject* computerDialog(const App& app, const char* name) { return app.window->findChild<QObject*>(name); }
    static QObject* computer() { return s_StandIns["ThisComputer"]; }
    static QStringList computerCalls() { return QVariant(listOf(computer()->property("calls"))).toStringList(); }

    static QVariantMap pairing(const char* id, const char* name, bool invitation = false, const char* pairedAs = "")
    {
        return { { "id", id }, { "name", name }, { "address", "192.168.0.23" }, { "invitation", invitation }, { "pairedAs", pairedAs } };
    }

    static QVariantMap pairedDevice(const char* uuid, const char* name, const char* access, qint64 expiresAt = 0)
    {
        return { { "uuid", uuid }, { "name", name }, { "access", access }, { "expires_at", expiresAt }, { "enabled", true }, { "expired", false } };
    }

    // Opens the page about this computer, in this state
    static void openComputer(App& app, const char* state = "on", bool allowed = true)
    {
        computer()->setProperty("state", state);
        computer()->setProperty("allowed", allowed);
        if (allowed) {
            computer()->setProperty("username", "maria");
            computer()->setProperty("pairings", QVariantList { pairing("p1", "Notebook da Ana"), pairing("p2", "PC do Bruno", true, "Bruno") });
            computer()->setProperty("devices", QVariantList { pairedDevice("d1", "Celular da Maria", "full"), pairedDevice("d2", "Tablet da sala", "view", 1924981200) });
        }
        app.eval("stackView.push('qrc:/gui/ThisComputerPage.qml')");
        app.settle();
    }

    static const QMap<QString, std::function<void(App&)>>& pages()
    {
        static const QMap<QString, std::function<void(App&)>> pages {
            { "list", [](App&) {} },
            { "settings", [](App& app) { app.eval("stackView.push('qrc:/gui/SettingsView.qml')"); } },
            { "none", [](App& app) { app.openPage(); } },
            { "busy", [](App& app) { app.account->setProperty("busy", true); app.openPage(); } },
            { "created", [](App& app) {
                app.account->setProperty("state", "member");
                app.account->setProperty("devices", QVariantList { device("a", "client", "Laptop", true) });
                app.openPage();
            } },
            { "member", [](App& app) { member(app); app.account->setProperty("conflict", true); app.account->setProperty("conflictWith", QStringList("Attic")); app.openPage(); } },
            { "recovered", [](App& app) { member(app); app.openPage(); app.page()->setProperty("recovered", true); } },
            { "rejoin", [](App& app) { member(app); app.account->setProperty("state", "rejoin"); app.openPage(); } },
            { "maybe-removed", [](App& app) { member(app); app.account->setProperty("state", "maybe_removed"); app.account->setProperty("doubtedBy", "Attic"); app.openPage(); } },
            { "damaged", [](App& app) { app.account->setProperty("state", "damaged"); app.openPage(); } },
            { "leave", [](App& app) { member(app); app.account->setProperty("devices", listOf(app.account->property("devices")).mid(0, 3)); app.openPage(); app.press("leave"); QTRY_VERIFY(app.window->findChild<QObject*>("leaveDialog")->property("opened").toBool()); } },
            { "add-connecting", [](App& app) { member(app); join(app, { { "state", "connecting" } }); app.openPage(); } },
            { "add-code", [](App& app) { member(app); app.openPage(); go(app, "add"); join(app, { { "state", "code" }, { "code", "7KQM-4XWT-9RBC-2HNP-VD5E" } }); } },
            { "add-unreached", [](App& app) { member(app); app.openPage(); go(app, "add"); join(app, { { "state", "compare" }, { "digits", "042917" }, { "name", "Attic" }, { "kind", "host" }, { "unreached", true } }); } },
            { "add-opening", [](App& app) { member(app); join(app, { { "state", "opening" } }); app.openPage(); } },
            { "add-compare", [](App& app) { member(app); join(app, { { "state", "compare" }, { "digits", "042917" }, { "name", "Attic" }, { "kind", "host" }, { "replaces", "Old attic" } }); app.openPage(); } },
            { "add-adding", [](App& app) { member(app); app.openPage(); go(app, "add"); join(app, { { "state", "approved" }, { "name", "Attic" }, { "kind", "host" }, { "adding", true } }); } },
            { "add-approved", [](App& app) { member(app); app.openPage(); go(app, "add"); join(app, { { "state", "approved" }, { "name", "Attic" }, { "kind", "host" } }); } },
            { "add-failed", [](App& app) { member(app); join(app, { { "state", "failed" }, { "reason", "interrupted" } }); app.openPage(); } },
            { "join-code", [](App& app) { app.openPage(); app.press("join"); } },
            { "join-looking", [](App& app) { join(app, { { "state", "looking" } }); app.openPage(); } },
            { "join-compare", [](App& app) { join(app, { { "state", "compare" }, { "digits", "042917" } }); app.openPage(); } },
            { "join-waiting", [](App& app) { join(app, { { "state", "waiting" } }); app.openPage(); } },
            { "join-joined", [](App& app) { member(app); join(app, { { "state", "joined" } }); app.openPage(); } },
            { "join-failed", [](App& app) { join(app, { { "state", "failed" }, { "reason", "nobody" } }); app.openPage(); } },
            { "recover", [](App& app) { app.openPage(); app.press("recover"); } },
            { "remove", [](App& app) { member(app); app.openPage(); app.press("remove1"); } },
            { "words", [](App& app) { member(app); app.openPage(); app.press("words"); } },
            { "merge", [](App& app) { member(app); app.account->setProperty("conflict", true); app.openPage(); app.press("merge"); } },
            { "merge-questions", [](App& app) {
                member(app);
                app.account->setProperty("questions", QVariantList { question("q", "client", "Tablet", true, ""), question("r", "host", "Attic", true, "Old attic"), question("s", "client", "Phone", false, "") });
                app.openPage();
                go(app, "merge");
            } },
            { "sheet-words", [](App& app) { member(app); app.account->setProperty("busy", true); app.makeSheet(WORDS); } },
            { "sheet-code", [](App& app) { member(app); app.makeSheet(WORDS); app.press("wordsNext"); } },
            { "sheet-saved", [](App& app) { member(app); app.makeSheet(""); App::evalIn(app.sheet(), "sheetDialog.saveTo(account.sheetFile())"); } },
            { "sheet-again", [](App& app) { member(app); App::evalIn(app.sheet(), QString("sheetDialog.show('', '%1', true)").arg(CODE)); App::evalIn(app.sheet(), "sheetDialog.saveTo(account.sheetFile())"); QTRY_VERIFY(app.sheet()->property("opened").toBool()); } },
            { "sheet-check", [](App& app) { member(app); app.makeSheet(WORDS); app.press("wordsNext"); app.press("codeNext"); app.press("checkButton"); } },
            { "message", [](App& app) { app.account->setProperty("conflictWith", QStringList("Attic")); app.finish("no_match"); QTRY_VERIFY(App::evalIn(app.sheet(), "messageDialog.opened").toBool()); } },
            { "invite-ready", [](App& app) { invited(app); } },
            { "invite-asking", [](App& app) { invited(app, "asking"); } },
            { "invite-number", [](App& app) { invited(app, "asking", "0429"); } },
            { "invite-connecting", [](App& app) { invited(app, "connecting"); } },
            { "invite-connected", [](App& app) { invited(app, "connected"); } },
            { "invite-unreachable", [](App& app) { invited(app, "unreachable"); } },
            { "invite-no-address", [](App& app) { invited(app, "no_address"); } },
            { "invite-other-certificate", [](App& app) { invited(app, "other_certificate"); } },
            { "invite-silent", [](App& app) { invited(app, "asking"); s_StandIns["Invite"]->setProperty("silent", true); } },
            { "invite-no-mailbox", [](App& app) { invited(app, "no_mailbox"); } },
            { "invite-refused", [](App& app) { invited(app, "refused"); } },
            { "computer-off", [](App& app) { openComputer(app, "off", false); } },
            { "computer-starting", [](App& app) { openComputer(app, "starting", false); } },
            { "computer-not-allowed", [](App& app) { openComputer(app, "on", false); } },
            { "computer-approval", [](App& app) { openComputer(app, "needsApproval", false); } },
            { "computer-no-answer", [](App& app) { openComputer(app, "noAnswer", false); } },
            { "computer-on", [](App& app) { openComputer(app); } },
            { "computer-guest", [](App& app) { openComputer(app); app.press("choose1"); app.type("pin", "1234"); app.item("turnOff")->forceActiveFocus(Qt::TabFocusReason); } },
            { "computer-by-hand", [](App& app) { computer()->setProperty("startsItself", "no"); openComputer(app); } },
            { "computer-by-hand-approval", [](App& app) { computer()->setProperty("startsItself", "needsApproval"); openComputer(app); } },
            { "computer-streaming-no-password", [](App& app) { openComputer(app); computer()->setProperty("streaming", true); computer()->setProperty("username", ""); } },
            { "computer-streaming", [](App& app) { openComputer(app); computer()->setProperty("streaming", true); } },
            { "computer-stock", [](App& app) { openComputer(app, "off", false); QMetaObject::invokeMethod(computer(), "stockFound"); QTRY_VERIFY(computerDialog(app, "stockDialog")->property("opened").toBool()); } },
            { "notice", [](App& app) { app.account->setProperty("notices", QVariantList { notice("used_code", "DESKTOP-OFFICE", "host") }); QTRY_VERIFY(!app.notice().isEmpty()); } },
        };
        return pages;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_Dir.isValid());
        m_Name = QCoreApplication::applicationName();
        QCoreApplication::setOrganizationName("remote-ultra-tests");
        QCoreApplication::setApplicationName("accountpages");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_Dir.path());

        if (!qEnvironmentVariableIsSet("REMOTE_ULTRA_TEST_PICTURES")) {
            qputenv("QT_QUICK_BACKEND", "software"); // no GPU, but it leaves shadows and what has one out of a picture
        }
        // As in main.cpp
        qputenv("QT_QUICK_CONTROLS_MATERIAL_THEME", "Dark");
        qputenv("QT_QUICK_CONTROLS_MATERIAL_ACCENT", "Purple");
        qputenv("QT_QUICK_CONTROLS_MATERIAL_VARIANT", "Dense");
        qputenv("QT_QUICK_CONTROLS_MATERIAL_PRIMARY", "#3F51B5");
        QQuickStyle::setStyle("Material");

        qmlRegisterSingletonType<QObject>("Account", 1, 0, "Account", [](QQmlEngine* engine, QJSEngine*) { return s_MakeAccount(engine); });
        qmlRegisterSingletonType<StreamingPreferences>("StreamingPreferences", 1, 0, "StreamingPreferences", [](QQmlEngine*, QJSEngine*) -> QObject* {
            QQmlEngine::setObjectOwnership(StreamingPreferences::get(), QQmlEngine::CppOwnership);
            return StreamingPreferences::get();
        });
        qmlRegisterType<QObject>("Session", 1, 0, "Session");
        qmlRegisterType<FakeComputers>("ComputerModel", 1, 0, "ComputerModel");
        qmlRegisterType<FakeApps>("AppModel", 1, 0, "AppModel");
        standIn("ComputerManager", "signal computerAddCompleted(var success, var blocked); signal quitAppCompleted(var error); function startPolling() {} function stopPollingAsync() {} property string added; "
                                   "function addNewHostManually(address) { added = address }");
        standIn("Invite", "property bool available: true; property string state: 'none'; property string number; property bool silent: false; property string name; property string reason; property var calls: []; "
                          "function take(text) { if (!text.startsWith('remote-ultra:')) return false; calls.push('take ' + text); state = 'ready'; return true } "
                          "function ask() { calls.push('ask'); state = 'asking' } function leave() { calls.push('leave'); state = 'none'; number = '' }");
        standIn("InviteOpener", "property string code; function clear() { code = '' }");
        standIn("AutoUpdateChecker", "signal updateAvailable(string version, string url)");
        standIn("SdlGamepadKeyNavigation", "property bool uiNavMode: false; function enable() {} function notifyWindowFocus(focus) {} function getConnectedGamepads() { return 0 } "
                                           "function setUiNavMode(on) { uiNavMode = on }");
        standIn("Product", "property string homepage: 'https://example.org'");
        standIn("ThisComputer", "property string state: 'off'; property string startsItself: 'yes'; property bool allowed: false; property bool asksToAllow: true; property bool busy: false; property bool streaming: false; "
                                "property var pairings: []; property var devices: []; property string username; property var calls: []; "
                                "signal stockFound(); signal approved(bool ok); signal passwordSet(bool ok); signal failed(string reason); "
                                "function watch(on) { calls.push('watch ' + on) } function turnOn(replace) { calls.push('turnOn ' + replace) } function turnOff() { calls.push('turnOff') } "
                                "function allow() { calls.push('allow') } function openApproval() { calls.push('openApproval') } "
                                "function approve(id, pin, name, access, seconds) { calls.push(['approve', id, pin, name, access, seconds].join(' ')) } "
                                "function refuse(id) { calls.push('refuse ' + id) } function remove(uuid) { calls.push('remove ' + uuid) } "
                                "function setPassword(user, password) { calls.push('setPassword ' + user + ' ' + password) } function openWebPage() { calls.push('openWebPage') }");
        standIn("Updater", "property bool available: false; property bool canInstall: false; property string version; property int percent: 0; property string problem; "
                           "signal found(); signal started(); signal failed(bool streaming)");
        standIn("SystemProperties", "property bool hasBrowser: true; property bool hasDesktopEnvironment: true; property bool hasDiscordIntegration: false; "
                                    "property bool hasHardwareAcceleration: true; property bool isDarwin: false; property bool rendererAlwaysFullScreen: false; "
                                    "property bool supportsHdr: true; property size maximumResolution: Qt.size(0, 0); property string unmappedGamepads; property string versionString: '1.0'; "
                                    "property bool usesMaterial3Theme: " QT_STRINGIFY(QT_VERSION_MINOR) " >= 5; "
                                    "function startAsyncLoad() {} function waitForAsyncLoad() {} function refreshDisplays() {} function getRefreshRate(i) { return 0 } "
                                    "function getNativeResolution(i) { return Qt.rect(0, 0, 0, 0) } function getSafeAreaResolution(i) { return Qt.rect(0, 0, 0, 0) }");
    }

    void init()
    {
        QSettings().clear();
        StreamingPreferences::get()->contactInternet = true;
    }

    void cleanupTestCase()
    {
        QCoreApplication::setOrganizationName(QString());
        QCoreApplication::setApplicationName(m_Name);
    }

    void standInHasWhatTheAccountHas()
    {
        QQmlEngine engine;
        const std::unique_ptr<QObject> fake(fakeAccount(&engine));
        const QMetaObject* there = fake->metaObject();
        const QMetaObject& real = Account::staticMetaObject;
        for (int i = real.propertyOffset(); i < real.propertyCount(); i++) {
            QVERIFY2(there->indexOfProperty(real.property(i).name()) >= 0, real.property(i).name());
        }
        QHash<QByteArray, int> methods;
        for (int i = there->methodOffset(); i < there->methodCount(); i++) {
            methods[there->method(i).name()] = there->method(i).parameterCount();
        }
        for (int i = real.methodOffset(); i < real.methodCount(); i++) {
            const QMetaMethod method = real.method(i);
            if (!(method.attributes() & QMetaMethod::Cloned)) { // one with a default argument
                QVERIFY2(methods.contains(method.name()) && methods[method.name()] == method.parameterCount(), method.methodSignature().constData());
            }
        }
    }

    void everyPageFitsAndIsReachedByKeys_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("language");
        for (const char* language : { "en", "pt_BR" }) {
            for (const QString& name : pages().keys()) {
                QTest::newRow(qPrintable(name + " " + language)) << name << language;
            }
        }
    }

    // At the size that the window has at first, which is smaller than 720p
    void everyPageFitsAndIsReachedByKeys()
    {
        QFETCH(QString, name);
        QFETCH(QString, language);
        App app({}, language);
        pages()[name](app);
        app.settle();
        const QRectF window(0, 0, app.window->width(), app.window->height());
        QCOMPARE(window.size(), QSizeF(1280, 600));

        const QString folder = qEnvironmentVariable("REMOTE_ULTRA_TEST_PICTURES");
        if (!folder.isEmpty()) {
            QTest::qWait(500); // the end of the animations, for the pictures alone
            QVERIFY(QDir().mkpath(folder) && app.window->grabWindow().save(folder + '/' + name + '-' + language + ".png"));
        }

        if (name != "settings") { // most of that page is upstream's
            QQuickItem* overlay = App::find(app.root(), [](QQuickItem* item) { return item->inherits("QQuickOverlay"); });
            App::find(app.root(), [&](QQuickItem* item) {
                if (item->isVisible() && item->inherits("QQuickText") && !item->property("text").toString().isEmpty()) {
                    const QRectF place = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
                    const bool fits = place.left() >= 0 && place.right() <= window.right() && (!overlay || !overlay->isAncestorOf(item) || window.contains(place));
                    if (!fits || item->property("truncated").toBool()) {
                        QTest::qFail(qPrintable("Cut off: " + item->property("text").toString()), __FILE__, __LINE__);
                    }
                }
                return false;
            });
        }

        // Each control in turn, from top to bottom, and in sight
        QObject* dialog = nullptr;
        for (QObject* popup : { app.sheet(), app.noticeDialog(), app.window->findChild<QObject*>("leaveDialog"), inviteDialog(app), App::evalIn(app.sheet(), "messageDialog").value<QObject*>(), computerDialog(app, "stockDialog") }) {
            dialog = popup && popup->property("visible").toBool() ? popup : dialog;
        }
        QQuickItem* within = dialog ? dialog->property("contentItem").value<QQuickItem*>()->parentItem() : qobject_cast<QQuickItem*>(app.page());
        QSet<QQuickItem*> controls;
        App::find(within, [&](QQuickItem* item) {
            if (item->isVisible() && item->isEnabled() && item->activeFocusOnTab() && (item->inherits("QQuickAbstractButton") || item->inherits("QQuickTextInput"))) {
                controls.insert(item);
            }
            return false;
        });
        if (name == "settings") {
            controls = { app.item("openAccount") };
        }
        QVERIFY(name == "busy" || name == "computer-starting" || !controls.isEmpty());
        if (name != "notice" && !name.startsWith("invite-") && (dialog || (name != "list" && name != "settings" && name != "busy" && name != "computer-starting"))) {
            QVERIFY(controls.contains(app.window->activeFocusItem()));
        }
        QList<QQuickItem*> reached;
        for (int i = 0; i < 80 && reached.size() < controls.size(); i++) {
            QQuickItem* item = app.window->activeFocusItem();
            QVERIFY(item);
            if (controls.contains(item) && !reached.contains(item)) {
                reached.append(item);
                const QRectF place = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
                QVERIFY2(window.contains(place), qPrintable(item->objectName()));
            }
            app.key(Qt::Key_Tab);
        }
        for (QQuickItem* item : controls) {
            QVERIFY2(reached.contains(item), qPrintable(item->objectName() + item->property("text").toString()));
        }
        for (int i = 1; i < reached.size(); i++) {
            QVERIFY2(reached[i]->mapToScene(QPointF()).y() > reached[i - 1]->mapToScene(QPointF()).y() - 10, qPrintable(reached[i]->property("text").toString()));
        }
        QVERIFY2(app.warnings.isEmpty(), qPrintable(app.warnings.join('\n')));
    }

    void computerStandInHasWhatTheRealOneHas()
    {
        App app;
        const QMetaObject* there = computer()->metaObject();
        const QMetaObject& real = ThisComputer::staticMetaObject;
        for (int i = real.propertyOffset(); i < real.propertyCount(); i++) {
            QVERIFY2(there->indexOfProperty(real.property(i).name()) >= 0, real.property(i).name());
        }
        for (int i = real.methodOffset(); i < real.methodCount(); i++) {
            const QMetaMethod method = real.method(i);
            bool found = method.name() == "changed";
            for (int j = there->methodOffset(); j < there->methodCount(); j++) {
                found = found || (there->method(j).name() == method.name() && there->method(j).parameterCount() == method.parameterCount());
            }
            QVERIFY2(found, method.methodSignature().constData());
        }
    }

    void computerWithoutAHostHasNoButton()
    {
        App app;
        QVERIFY(app.item("openThisComputer"));
        computer()->setProperty("state", "unavailable");
        QVERIFY(!app.item("openThisComputer"));
    }

    void computerIsWatchedWhileItsPageIsOpen()
    {
        App app;
        app.press("openThisComputer");
        QCOMPARE(computerCalls(), QStringList("watch true"));
        QCOMPARE(app.window->activeFocusItem(), app.item("turnOn"));
        app.key(Qt::Key_Return);
        app.key(Qt::Key_Escape);
        QCOMPARE(computerCalls(), QStringList({ "watch true", "turnOn false", "watch false" }));
        QVERIFY(!app.item("turnOn"));
    }

    void failureToTurnOnOffersHelp_data()
    {
        QTest::addColumn<QString>("reason");
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("help");
#ifdef Q_OS_WIN32
        const bool onWindows = true;
#else
        const bool onWindows = false; // the page behind it is about Windows
#endif
        QTest::newRow("turning on") << "turnOn" << "That did not work" << onWindows;
        QTest::newRow("not restored") << "notRestored" << "Restart this computer" << false;
        QTest::newRow("not copied") << "notCopied" << "The settings of Sunshine could not be copied" << onWindows;
        QTest::newRow("anything else") << "" << "That did not work" << false;
    }

    void failureToTurnOnOffersHelp()
    {
        QFETCH(QString, reason);
        QFETCH(QString, text);
        QFETCH(bool, help);
        App app;
        openComputer(app, "off", false);
        QMetaObject::invokeMethod(computer(), "failed", Q_ARG(QString, reason));
        QObject* dialog = computerDialog(app, "failedDialog");
        QTRY_VERIFY(dialog->property("opened").toBool());
        QVERIFY2(dialog->property("text").toString().contains(text), qPrintable(dialog->property("text").toString()));
        QCOMPARE(App::evalIn(dialog, "footer.standardButton(Dialog.Help) !== null").toBool(), help);
        QCOMPARE(dialog->property("helpUrl").toString(), "https://example.org#turn-on-failed");
    }

    void hostStartedByHandCanBeKeptOn()
    {
        App app;
        openComputer(app);
        QVERIFY(!app.item("turnOn") && !app.item("onceText"));
        computer()->setProperty("startsItself", "no");
        app.settle();
        QVERIFY(app.item("onceText") && app.item("turnOff"));
        app.press("turnOn");
        QVERIFY(computerCalls().contains("turnOn false"));
    }

    void macSaysWhatTurningOnDoesToAHostOpenedByHand()
    {
        App app;
        openComputer(app, "off", false);
        s_StandIns["SystemProperties"]->setProperty("isDarwin", true);
        QObject* dialog = computerDialog(app, "macDialog");
        QVERIFY(!dialog->property("text").toString().contains("cut off"));
        computer()->setProperty("state", "on");
        computer()->setProperty("startsItself", "no");
        app.settle();
        app.press("turnOn");
        QTRY_VERIFY(dialog->property("opened").toBool());
        QVERIFY(dialog->property("text").toString().contains("cut off"));
        QVERIFY(!computerCalls().contains("turnOn false"));
    }

    void onceTextNamesTheButtonThatHelps()
    {
        App app;
        computer()->setProperty("startsItself", "needsApproval");
        openComputer(app);
        QVERIFY(app.item("openApproval") && !app.item("turnOn"));
        QVERIFY(app.item("onceText")->property("text").toString().contains("Open System Settings"));
    }

    void webPageWithoutAPasswordIsNoWayOutOfAStream()
    {
        App app;
        openComputer(app);
        computer()->setProperty("streaming", true);
        QVERIFY(app.item("moreSettings"));
        QVERIFY(app.item("streamingText")->property("text").toString().contains("More settings"));
        computer()->setProperty("username", "");
        QVERIFY(!app.item("moreSettings"));
        QVERIFY(app.item("streamingText")->property("text").toString().endsWith("End the stream first."));
    }

    void controlIsTurnedOffOnlyAfterAYes()
    {
        App app;
        openComputer(app);
        app.press("turnOff");
        QObject* dialog = computerDialog(app, "turnOffDialog");
        QTRY_VERIFY(dialog->property("opened").toBool());
        QVERIFY(!computerCalls().contains("turnOff"));
        app.key(Qt::Key_Return); // once more, by mistake
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(!computerCalls().contains("turnOff"));
        app.press("turnOff");
        QTRY_VERIFY(dialog->property("opened").toBool());
        QMetaObject::invokeMethod(dialog, "accept");
        QVERIFY(computerCalls().contains("turnOff"));
    }

    void focusStaysWithItsRow_data()
    {
        QTest::addColumn<QString>("focused");
        QTest::addColumn<QStringList>("pairings");
        QTest::addColumn<QStringList>("devices");
        QTest::addColumn<QString>("expected");
        QTest::newRow("another request comes") << "refuse1" << QStringList({ "p1", "p2", "p3" }) << QStringList({ "d1", "d2" }) << "refuse1";
        QTest::newRow("another request comes first") << "refuse1" << QStringList({ "p3", "p1", "p2" }) << QStringList({ "d1", "d2" }) << "refuse2";
        QTest::newRow("another request takes its place") << "refuse0" << QStringList({ "p3", "p2" }) << QStringList({ "d1", "d2" }) << "choose0";
        QTest::newRow("its request ends") << "refuse1" << QStringList("p1") << QStringList({ "d1", "d2" }) << "choose0";
        QTest::newRow("all requests end") << "choose0" << QStringList() << QStringList({ "d1", "d2" }) << "remove0";
        QTest::newRow("its device goes") << "remove1" << QStringList({ "p1", "p2" }) << QStringList("d1") << "remove0";
        QTest::newRow("another device goes") << "remove1" << QStringList({ "p1", "p2" }) << QStringList("d2") << "remove0";
        QTest::newRow("nothing is left") << "remove0" << QStringList() << QStringList() << "userName";
    }

    void focusStaysWithItsRow()
    {
        QFETCH(QString, focused);
        QFETCH(QStringList, pairings);
        QFETCH(QStringList, devices);
        QFETCH(QString, expected);
        App app;
        openComputer(app);
        app.item(focused)->forceActiveFocus(Qt::TabFocusReason);
        QVariantList asking, paired;
        for (const QString& id : pairings) {
            asking.append(pairing(qPrintable(id), "Notebook"));
        }
        for (const QString& id : devices) {
            paired.append(pairedDevice(qPrintable(id), "Celular", "full"));
        }
        computer()->setProperty("pairings", asking);
        computer()->setProperty("devices", paired);
        app.settle();
        QVERIFY(app.window->activeFocusItem());
        QCOMPARE(app.window->activeFocusItem()->objectName(), expected);
    }

    void focusLeavesTheFormForItsRequest_data()
    {
        QTest::addColumn<QString>("way");
        QTest::newRow("escape") << "escape";
        QTest::newRow("cancel") << "cancelRequest";
        QTest::newRow("pair") << "pair";
    }

    void focusLeavesTheFormForItsRequest()
    {
        QFETCH(QString, way);
        App app;
        openComputer(app);
        app.press("choose1");
        QTRY_COMPARE(app.window->activeFocusItem(), app.item("pin"));
        app.type("pin", "0429");
        if (way == "escape") {
            app.key(Qt::Key_Escape);
        }
        else {
            app.press(qPrintable(way));
        }
        app.settle();
        QCOMPARE(app.window->activeFocusItem(), app.item("choose1"));
    }

    void computerIsNotWatchedWhileTheWindowIsMinimized()
    {
        App app;
        openComputer(app);
        app.window->showMinimized();
        QTRY_COMPARE(computerCalls().last(), "watch false");
        app.window->showNormal();
        QTRY_COMPARE(computerCalls().last(), "watch true");
    }

    void stockIsReplacedOnlyAfterAYes()
    {
        App app;
        openComputer(app, "off", false);
        QMetaObject::invokeMethod(computer(), "stockFound");
        QObject* dialog = computerDialog(app, "stockDialog");
        QTRY_VERIFY(dialog->property("opened").toBool());
        QVERIFY(dialog->property("text").toString().startsWith("Sunshine is on this computer"));
        QVERIFY(!computerCalls().contains("turnOn true"));
        QMetaObject::invokeMethod(dialog, "accept");
        QVERIFY(computerCalls().contains("turnOn true"));
    }

    void ownDeviceGetsFullControlWithoutEnd()
    {
        App app;
        openComputer(app);
        app.press("choose0");
        QTRY_COMPARE(app.window->activeFocusItem(), app.item("pin"));
        app.type("pin", "0429");
        QVERIFY(!app.item("pair")->isEnabled()); // whose device is it?
        app.item("who")->setProperty("currentIndex", 1);
        app.press("pair");
        QVERIFY(computerCalls().contains("approve p1 0429 Notebook da Ana full 0"));
        QVERIFY(!app.item("pin"));
        QMetaObject::invokeMethod(computer(), "approved", Q_ARG(bool, true));
        QCOMPARE(app.item("pairingStatus")->property("text").toString(), "Notebook da Ana is paired.");
    }

    void invitedGuestGetsTheLeastUnlessToldOtherwise()
    {
        App app;
        openComputer(app);
        app.press("choose1");
        QVERIFY(!app.item("who")->isEnabled());
        app.type("pin", "0429");
        app.press("pair");
        QVERIFY(computerCalls().contains("approve p2 0429 PC do Bruno view 7200"));
    }

    void guestGetsWhatWasChosen()
    {
        App app;
        openComputer(app);
        app.press("choose0");
        app.type("pin", "0429");
        app.item("who")->setProperty("currentIndex", 2);
        app.item("level")->setProperty("currentIndex", 1);
        app.item("duration")->setProperty("currentIndex", 2);
        app.press("pair");
        QVERIFY(computerCalls().contains("approve p1 0429 Notebook da Ana gamepad 604800"));
    }

    void anotherRequestNeverTakesThePlaceOfTheChosenOne()
    {
        App app;
        openComputer(app);
        app.press("choose0");
        app.type("pin", "0429");
        computer()->setProperty("pairings", QVariantList { pairing("p3", "Notebook da Ana") });
        app.settle();
        QVERIFY(!app.item("pin"));
        app.press("choose0");
        QCOMPARE(app.item("pin")->property("text").toString(), QString());
    }

    void nothingIsApprovedDuringAStream()
    {
        App app;
        openComputer(app);
        app.press("choose1");
        app.type("pin", "0429");
        computer()->setProperty("streaming", true);
        app.settle();
        QVERIFY(app.item("streamingText"));
        for (const char* name : { "pin", "who", "level", "duration", "pair", "choose0", "choose1", "userName", "newPassword", "repeated", "savePassword" }) {
            QVERIFY2(app.item(name) && !app.item(name)->isEnabled(), name);
        }
        QCOMPARE(app.item("pin")->property("text").toString(), QString());
        QVERIFY(app.item("refuse0")->isEnabled());
    }

    void namesOfDevicesAreNotRead()
    {
        App app;
        openComputer(app);
        computer()->setProperty("pairings", QVariantList { pairing("p1", "<b>Ana</b>") });
        computer()->setProperty("devices", QVariantList { pairedDevice("d1", "<b>Ana</b>", "full") });
        app.settle();
        int found = 0;
        App::find(app.root(), [&](QQuickItem* item) {
            if (item->isVisible() && item->inherits("QQuickText") && item->property("text").toString().contains("<b>")) {
                if (item->property("textFormat").toInt() != Qt::PlainText) {
                    QTest::qFail(item->metaObject()->className(), __FILE__, __LINE__);
                }
                found++;
            }
            return false;
        });
        QCOMPARE(found, 2);
    }

    void deviceIsRemovedOnlyAfterAYes()
    {
        App app;
        openComputer(app);
        app.press("remove1");
        QObject* dialog = computerDialog(app, "removeDialog");
        QTRY_VERIFY(dialog->property("opened").toBool());
        // Another list must not change what the question is about
        computer()->setProperty("devices", QVariantList { pairedDevice("d1", "Celular da Maria", "full"), pairedDevice("d9", "Outro", "full") });
        QVERIFY(!computerCalls().contains("remove d2"));
        QMetaObject::invokeMethod(dialog, "accept");
        QVERIFY(computerCalls().contains("remove d2"));
    }

    void focusReturnsToWhereItWas()
    {
        App app;
        openComputer(app);
        app.item("refuse1")->forceActiveFocus(Qt::TabFocusReason);
        computer()->setProperty("busy", true);
        app.settle();
        computer()->setProperty("busy", false);
        app.settle();
        QCOMPARE(app.window->activeFocusItem(), app.item("refuse1"));
    }

    void webPageNeedsAPassword()
    {
        App app;
        openComputer(app);
        computer()->setProperty("username", "");
        app.press("moreSettings");
        QCOMPARE(app.window->activeFocusItem(), app.item("userName"));
        QVERIFY(!computerCalls().contains("openWebPage"));
        computer()->setProperty("username", "maria");
        app.press("moreSettings");
        QVERIFY(computerCalls().contains("openWebPage"));
    }

    void passwordIsTypedTwice()
    {
        App app;
        openComputer(app);
        app.type("newPassword", "one");
        app.type("repeated", "two");
        app.press("savePassword");
        QVERIFY(!QStringList(computerCalls()).join(' ').contains("setPassword"));
        app.type("repeated", "one");
        app.press("savePassword");
        QVERIFY(computerCalls().contains("setPassword maria one"));
        QMetaObject::invokeMethod(computer(), "passwordSet", Q_ARG(bool, true));
        QCOMPARE(app.item("newPassword")->property("text").toString(), QString());
    }

    void nothingShowsWithoutAMailbox()
    {
        App app([](QObject* account) { account->setProperty("available", false); });
        QVERIFY(!app.item("accountLine"));
        app.eval("stackView.push('qrc:/gui/SettingsView.qml')");
        app.settle();
        QVERIFY(!app.item("openAccount"));
        QCOMPARE(app.calls(), QStringList());
    }

    void hostsAreAskedWheneverTheListOpens()
    {
        App app;
        QCOMPARE(app.calls(), QStringList("refresh"));
        app.eval("stackView.push('qrc:/gui/SettingsView.qml')");
        app.settle();
        app.eval("goBack()");
        app.settle();
        QCOMPARE(app.calls(), QStringList({ "refresh", "refresh" }));
    }

    void emptyListLeadsToTheAccount()
    {
        App app;
        QCOMPARE(app.window->activeFocusItem(), app.item("accountLine"));
        app.key(Qt::Key_Return);
        QVERIFY(app.item("create"));
        app.key(Qt::Key_Escape);
        QVERIFY(app.item("accountLine"));
    }

    void firstComputerTakesTheKeysFromTheLine()
    {
        App app;
        auto model = app.page()->property("computerModel").value<QStandardItemModel*>();
        auto computer = new QStandardItem("Attic");
        for (int role = Qt::UserRole; role <= Qt::UserRole + 5; role++) {
            computer->setData(role == Qt::UserRole + 3 || role == Qt::UserRole + 4 ? QVariant("") : QVariant(false), role);
        }
        model->appendRow(computer);
        app.settle();
        QVERIFY(!app.item("accountLine"));
        app.key(Qt::Key_Right);
        QCOMPARE(app.page()->property("currentIndex").toInt(), 0);
        QVERIFY(app.page()->property("activeFocus").toBool());
    }

    void createdAccountIsConfirmedWithTwoWords()
    {
        App app;
        app.openPage();
        app.press("create");
        app.makeSheet(WORDS);
        app.finish("");
        const QStringList words = QString(WORDS).split(' ');
        app.press("wordsNext");
        app.press("codeNext");
        app.type("firstWord", "wrong");
        app.press("checkButton");
        QVERIFY(app.sheet()->property("visible").toBool());
        QVERIFY(!app.calls().contains("confirmSheet"));

        const QVariantList asked = listOf(app.sheet()->property("asked"));
        QCOMPARE(asked.size(), 2);
        QVERIFY(asked[0].toInt() < asked[1].toInt() && asked[1].toInt() < 5);
        app.type("firstWord", ' ' + words[asked[0].toInt()].toUpper());
        app.type("secondWord", words[asked[1].toInt()]);
        app.press("checkButton");

        QTRY_VERIFY(!app.sheet()->property("visible").toBool());
        QCOMPARE(app.calls(), QStringList({ "refresh", "create", "confirmWords true", "confirmSheet" }));
        QCOMPARE(app.sheet()->property("words").toString(), QString());
        QCOMPARE(app.sheet()->property("code").toString(), QString());
    }

    void sheetCantBeClosedUnread()
    {
        App app;
        app.makeSheet(WORDS);
        app.key(Qt::Key_Escape);
        QVERIFY(app.sheet()->property("visible").toBool());
        QCOMPARE(app.sheet()->property("words").toString(), QString(WORDS));
    }

    void unsavedCodeIsShownAtTheNextStart()
    {
        App app([](QObject* account) {
            account->setProperty("state", "member");
            account->setProperty("unsavedCode", CODE);
        });
        QTRY_VERIFY(app.sheet()->property("opened").toBool());
        QCOMPARE(app.sheet()->property("code").toString(), QString(CODE));
        QVERIFY(app.sheet()->property("again").toBool());
        app.press("codeNext");
        QTRY_VERIFY(!app.sheet()->property("visible").toBool());
        QVERIFY(app.calls().contains("confirmSheet"));
        app.settle();
        QCOMPARE(app.message(), QString()); // the code is the valid one
    }

    void codeThatAnotherDeviceReplacedIsNotShown()
    {
        App app([](QObject* account) {
            account->setProperty("state", "member");
            account->setProperty("unsavedCode", CODE);
        });
        QTRY_VERIFY(app.sheet()->property("opened").toBool());
        QMetaObject::invokeMethod(app.account, "changed");
        QVERIFY(app.sheet()->property("visible").toBool());
        app.account->setProperty("unsavedCode", "");
        QMetaObject::invokeMethod(app.account, "changed");
        QMetaObject::invokeMethod(app.account, "changed");
        QTRY_VERIFY(app.message().contains("a newer recovery code"));
        QVERIFY(!app.sheet()->property("visible").toBool());
        QVERIFY(!app.calls().contains("confirmSheet"));
        app.closeMessage();
        QCOMPARE(app.message(), QString()); // once
    }

    void newCodeThatAnotherDeviceReplacedIsTakenAway()
    {
        App app;
        member(app);
        app.account->setProperty("unsavedCode", CODE);
        app.makeSheet("");
        QMetaObject::invokeMethod(app.account, "changed");
        QVERIFY(app.sheet()->property("visible").toBool());
        app.account->setProperty("unsavedCode", "");
        QMetaObject::invokeMethod(app.account, "changed");
        QTRY_VERIFY(app.message().contains("a newer recovery code"));
        QVERIFY(!app.sheet()->property("visible").toBool());
        QVERIFY(!app.calls().contains("confirmSheet"));
    }

    void newWordsThatWaitStayOnTheScreen()
    {
        App app;
        member(app);
        app.account->setProperty("busy", true);
        app.makeSheet(WORDS);
        QMetaObject::invokeMethod(app.account, "changed");
        app.settle();
        QVERIFY(app.sheet()->property("opened").toBool());
        QCOMPARE(app.message(), QString());
    }

    void sheetGetsTheKeysBackFromAPageBehindIt()
    {
        App app;
        app.makeSheet("");
        app.eval("stackView.currentItem.forceActiveFocus()");
        QVERIFY(app.eval("stackView.activeFocus").toBool());
        QTRY_COMPARE(app.window->activeFocusItem(), app.item("saveButton"));
    }

    void dialogUnderAMessageGetsTheKeysBack()
    {
        App app;
        app.eval("addPcDialog.open()");
        QTRY_VERIFY(app.eval("addPcDialog.opened").toBool());
        app.finish("offline");
        QTRY_VERIFY(App::evalIn(app.sheet(), "messageDialog.opened").toBool());
        app.closeMessage();
        QTRY_COMPARE(app.window->activeFocusItem(), app.eval("editText").value<QQuickItem*>());
    }

    void misusedCodeIsToldOnAnyPage()
    {
        App app;
        app.account->setProperty("notices", QVariantList { notice("used_code", "Attic", "host") });
        QTRY_VERIFY(app.notice().startsWith("After you added \"Attic\", another device used the same code"));
    }

    void noticeClosesOnlyWithItsButton()
    {
        App app;
        app.account->setProperty("notices", QVariantList { notice("added", "Attic", "host") });
        QTRY_VERIFY(!app.notice().isEmpty());

        app.key(Qt::Key_Return);
        app.key(Qt::Key_Space);
        app.key(Qt::Key_Escape);
        QTest::mouseClick(app.window, Qt::LeftButton, Qt::NoModifier, QPoint(5, app.window->height() - 5));
        app.settle();
        QVERIFY(!app.notice().isEmpty());
        QVERIFY(!app.calls().contains("noticed Attic"));

        app.key(Qt::Key_Down);
        app.key(Qt::Key_Return);
        QTRY_VERIFY(!app.noticeDialog()->property("visible").toBool());
        QVERIFY(app.calls().contains("noticed Attic"));
    }

    void nextNoticeDoesntStartAtItsButton()
    {
        App app;
        app.account->setProperty("notices", QVariantList { notice("added", "Attic", "host"), notice("added", "Phone", "client") });
        QTRY_VERIFY(app.notice().contains("\"Attic\""));
        app.press("noticeButton");
        // Also while it fades in
        QTRY_VERIFY(app.noticeDialog()->property("visible").toBool() && App::evalIn(app.sheet(), "noticeLabel.text").toString().contains("\"Phone\""));
        app.key(Qt::Key_Return);
        QVERIFY(!app.calls().contains("noticed Phone"));
        QTRY_VERIFY(app.notice().contains("\"Phone\""));
    }

    void unreadNoticeIsShownAtTheNextStart()
    {
        App app([](QObject* account) { account->setProperty("notices", QVariantList { notice("added", "Attic", "host") }); });
        QTRY_VERIFY(app.notice().contains("\"Attic\""));
    }

    // The other device can answer at any moment, also while the person presses Cancel
    void digitsAreNotConfirmedByAKeyForSomethingElse()
    {
        App app;
        app.openPage();
        go(app, "join");
        join(app, { { "state", "looking" } });
        app.settle();
        join(app, { { "state", "compare" }, { "digits", "042917" } });
        app.settle();
        QCOMPARE(app.window->activeFocusItem(), app.item("joinBack"));
        app.key(Qt::Key_Return);
        QVERIFY(!app.calls().contains("confirmDigits"));
    }

    void digitsOnTheOtherSideWaitForTheWords()
    {
        App app;
        member(app);
        app.openPage();
        go(app, "add");
        join(app, { { "state", "opening" } });
        app.settle();
        join(app, { { "state", "compare" }, { "digits", "042917" }, { "name", "Attic" }, { "kind", "host" } });
        app.settle();
        QCOMPARE(app.window->activeFocusItem(), app.item("approveWords"));
    }

    void heldKeyPressesNothing()
    {
        App app;
        app.openPage();
        go(app, "join");
        join(app, { { "state", "looking" } });
        app.settle();
        QCOMPARE(app.window->activeFocusItem(), app.item("joinBack"));
        QKeyEvent repeated(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, "\r", true);
        QCoreApplication::sendEvent(app.window, &repeated);
        app.settle();
        QVERIFY(!app.calls().contains("cancelJoin"));
    }

    void endOfTheAdditionLeadsToTheDevices()
    {
        App app;
        pages()["add-approved"](app);
        app.settle();
        join(app, {});
        app.settle();
        QVERIFY(app.item("add"));
    }

    void escapeDoesntHideAChangeThatGoesOn()
    {
        App app;
        app.openPage();
        app.press("recover");
        app.account->setProperty("busy", true);
        app.key(Qt::Key_Escape);
        QVERIFY(app.item("recoverNow"));
        app.account->setProperty("busy", false);
        member(app);
        app.finish("");
        QVERIFY(app.page()->property("recovered").toBool());
    }

    void doubtThatPassesDoesntHideTheCode()
    {
        App app;
        member(app);
        app.openPage();
        go(app, "add");
        app.account->setProperty("busy", true);
        app.account->setProperty("state", "maybe_removed");
        app.account->setProperty("state", "member");
        app.account->setProperty("busy", false);
        join(app, { { "state", "code" }, { "code", "7KQM-4XWT-9RBC-2HNP-VD5E" } });
        app.finish("");
        QVERIFY(app.item("code"));
    }

    void coveredPageLeavesTheKeysAlone()
    {
        App app;
        join(app, { { "state", "waiting" } });
        app.openPage();
        app.eval("stackView.push('qrc:/gui/SettingsView.qml')");
        app.settle();
        QQuickItem* focused = app.window->activeFocusItem();
        join(app, { { "state", "joined" } });
        app.settle();
        QCOMPARE(app.window->activeFocusItem(), focused);
    }

    void namesStayWhereTheyBelong()
    {
        App app;
        member(app);
        app.account->setProperty("questions", QVariantList { question("r", "host", "New %2", true, "Old") });
        app.openPage();
        go(app, "merge");
        QVERIFY(App::find(app.root(), [](QQuickItem* item) { return item->property("text").toString().startsWith("\"New %2\" joined the account again, in place of \"Old\""); }));
    }

    void refusedNewWordsStayOut()
    {
        App app;
        member(app);
        app.account->setProperty("busy", true);
        app.makeSheet(WORDS);
        App::evalIn(app.sheet(), "sheetDialog.cancel()");
        QTRY_VERIFY(app.message().contains("old words are still valid"));
        QVERIFY(app.calls().contains("confirmWords false"));
        QVERIFY(!app.calls().contains("confirmSheet"));
    }

    void newWordsThatDidNotWorkAreCalledInvalid()
    {
        App app;
        member(app);
        app.account->setProperty("busy", true);
        app.makeSheet(WORDS);
        App::evalIn(app.sheet(), "sheetDialog.done()");
        app.finish("list_changed");
        QTRY_VERIFY(app.message().contains("destroy them"));
        app.closeMessage();
        app.finish("list_changed");
        QTRY_VERIFY(!app.message().isEmpty());
        QVERIFY(!app.message().contains("destroy them"));
    }

    void typedWordsAreForgotten_data()
    {
        QTest::addColumn<QString>("step");
        QTest::addColumn<QString>("field");
        QTest::addColumn<QString>("button");
        QTest::addColumn<QString>("call");
        QTest::newRow("add") << "add" << "approveWords" << "approve" << QString("approve ") + WORDS;
        QTest::newRow("recover") << "recover" << "recoverWords" << "recoverNow" << QString("recover  ") + WORDS;
        QTest::newRow("remove") << "remove" << "removeWords" << "removeNow" << QString("remove b ") + WORDS;
        QTest::newRow("words") << "words" << "oldWords" << "wordsNow" << QString("changeWords ") + WORDS;
        QTest::newRow("merge") << "merge" << "mergeWords" << "mergeNow" << QString("merge ") + WORDS + ' ';
        QTest::newRow("merge, theirs") << "merge" << "theirWords" << "mergeNow" << QString("merge  ") + WORDS;
    }

    void typedWordsAreForgotten()
    {
        QFETCH(QString, step);
        QFETCH(QString, field);
        QFETCH(QString, button);
        QFETCH(QString, call);
        App app;
        if (step != "recover") {
            member(app);
        }
        if (step == "add") {
            join(app, { { "state", "compare" }, { "digits", "042917" }, { "name", "Attic" }, { "kind", "host" } });
        }
        app.openPage();
        app.page()->setProperty("removing", device("b", "host", "Attic"));
        go(app, qPrintable(step));
        QQuickItem* typed = app.item(field);
        QVERIFY(typed);

        // The call returned
        app.type(qPrintable(field), WORDS);
        app.press(qPrintable(button));
        QVERIFY2(app.calls().contains(call), qPrintable(app.calls().join('|')));
        app.finish("wrong_words");
        QCOMPARE(typed->property("text").toString(), QString());
        QMetaObject::invokeMethod(typed, "undo");
        QCOMPARE(typed->property("text").toString(), QString());
        app.closeMessage();

        // The person left the step
        app.type(qPrintable(field), WORDS);
        go(app, "");
        QCOMPARE(typed->property("text").toString(), QString());

        // The page closes
        if (step == "add") {
            join(app, { { "state", "compare" }, { "digits", "042917" }, { "name", "Attic" }, { "kind", "host" } });
        }
        go(app, qPrintable(step));
        app.type(qPrintable(field), WORDS);
        QPointer<QQuickItem> left = typed;
        app.eval("goBack()");
        QCOMPARE(left ? left->property("text").toString() : QString(), QString());
    }

    void closingThePageEndsOnlyWhatNobodyAgreedTo_data()
    {
        QTest::addColumn<QString>("state");
        QTest::addColumn<bool>("ends");
        for (const char* state : { "connecting", "code", "opening", "compare", "looking", "failed", "joined" }) {
            QTest::newRow(state) << state << true;
        }
        QTest::newRow("waiting") << "waiting" << false;
        QTest::newRow("approved") << "approved" << false;
    }

    void closingThePageEndsOnlyWhatNobodyAgreedTo()
    {
        QFETCH(QString, state);
        QFETCH(bool, ends);
        App app;
        app.openPage();
        join(app, { { "state", state } });
        app.eval("goBack()");
        app.settle();
        QCOMPARE(app.calls().contains("cancelJoin"), ends);
        QCOMPARE(s_StandIns["SdlGamepadKeyNavigation"]->property("uiNavMode").toBool(), false);
    }

    void escapeGoesBackOneStep()
    {
        App app;
        member(app);
        app.openPage();
        app.press("words");
        QVERIFY(app.item("oldWords"));
        app.key(Qt::Key_Escape);
        QVERIFY(app.item("add"));
        app.key(Qt::Key_Escape);
        QVERIFY(!app.item("add"));
    }

    void newsKeepTheFocus()
    {
        App app;
        member(app);
        app.openPage();
        app.item("remove2")->forceActiveFocus(Qt::TabFocusReason);
        QVariantList devices = listOf(app.account->property("devices"));
        QVariantMap attic = devices[2].toMap();
        attic["confirmed"] = true;
        devices[2] = attic;
        app.account->setProperty("devices", devices);
        app.settle();
        QCOMPARE(app.window->activeFocusItem(), app.item("remove2"));
    }

    void deviceThatMayBeRemovedCanOnlyLeave()
    {
        App app;
        member(app);
        app.account->setProperty("state", "maybe_removed");
        app.openPage();
        QVERIFY(app.item("leaveBroken"));
        QVERIFY(!app.item("add") && !app.item("words") && !app.item("remove1"));
    }

    void personChoosesWhereTheSheetGoes()
    {
        if (qEnvironmentVariableIsSet("REMOTE_ULTRA_TEST_PICTURES")) {
            QSKIP("The dialog of the system would stay open");
        }
        App app;
        app.makeSheet("");
        app.press("saveButton");
        if (QT_VERSION < QT_VERSION_CHECK(6, 3, 0)) { // no dialog that could offer a new name
            QVERIFY(!app.sheet()->property("path").toString().isEmpty());
            return;
        }
        QObject* dialog = App::evalIn(app.sheet(), "fileDialog.item").value<QObject*>();
        QVERIFY(dialog);
        QVERIFY2(dialog->property("visible").toBool(), qPrintable(app.all.join('\n')));
        const QUrl offered = dialog->property("selectedFile").toUrl();
        QVERIFY2(offered.fileName().startsWith("remote-ultra-recovery-"), qPrintable(offered.toString()));
        QVERIFY(app.sheet()->property("path").toString().isEmpty());

        QMetaObject::invokeMethod(dialog, "chosen", Q_ARG(QUrl, QUrl("file:///D:/my%20sheet.txt")));

        QVERIFY(app.calls().contains("saveSheet file:///D:/my%20sheet.txt"));
        QVERIFY(!app.sheet()->property("path").toString().isEmpty());
        QMetaObject::invokeMethod(dialog, "close");
    }

    void removedComputerIsHiddenOnRequest()
    {
        App app;
        member(app);
        app.openPage();
        QVERIFY(!app.item("dismiss0")); // a computer that stays is not hidden
        app.press("dismiss1");
        QVERIFY(app.calls().contains("dismiss e"));
    }

    void leavingAsksFirst()
    {
        App app;
        member(app);
        app.openPage();
        app.press("leave");
        QObject* dialog = app.window->findChild<QObject*>("leaveDialog");
        QTRY_VERIFY(dialog->property("opened").toBool());
        QVERIFY(!app.calls().contains("leave"));
        QMetaObject::invokeMethod(dialog, "accept");
        app.settle();
        QVERIFY(app.calls().contains("leave"));
    }

    void leavingStartsAtNo_data()
    {
        QTest::addColumn<int>("layout"); // DialogButtonBox.ButtonLayout
        QTest::newRow("Windows") << 0;
        QTest::newRow("GNOME, Yes last") << 3;
    }

    void leavingStartsAtNo()
    {
        QFETCH(int, layout);
        App app;
        member(app);
        app.openPage();
        QObject* dialog = app.window->findChild<QObject*>("leaveDialog");
        App::evalIn(dialog, QString("footer.buttonLayout = %1").arg(layout));
        app.press("leave");
        QTRY_VERIFY(dialog->property("opened").toBool());
        QObject* yes = App::evalIn(dialog, "footer.standardButton(0x4000)").value<QObject*>(); // Dialog.Yes
        QObject* no = App::evalIn(dialog, "footer.standardButton(0x10000)").value<QObject*>();
        QVERIFY(yes && no);
        QCOMPARE(App::evalIn(dialog, "footer.itemAt(footer.count - 1)").value<QObject*>(), layout == 3 ? yes : no);

        QCOMPARE(static_cast<QObject*>(app.window->activeFocusItem()), no);
        app.key(Qt::Key_Return);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(!app.calls().contains("leave"));
    }

    void leavingWarnsWhileAComputerIsBehind()
    {
        App app;
        member(app);
        app.openPage();
        QObject* dialog = app.window->findChild<QObject*>("leaveDialog");
        QVERIFY(dialog->property("text").toString().contains("Some of your computers may not have the newest list yet"));
        app.account->setProperty("unconfirmed", QVariantList());
        QVERIFY(!dialog->property("text").toString().contains("newest list"));
        app.account->setProperty("hiddenUnconfirmed", true);
        QVERIFY(dialog->property("text").toString().contains("newest list"));
    }

    void leavingStartsAtNoAlsoTheSecondTime()
    {
        App app;
        member(app);
        app.openPage();
        QObject* dialog = app.window->findChild<QObject*>("leaveDialog");
        app.press("leave");
        QTRY_VERIFY(dialog->property("opened").toBool());
        QMetaObject::invokeMethod(App::evalIn(dialog, "footer.standardButton(0x4000)").value<QObject*>(), "forceActiveFocus");
        app.key(Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        // What gets the keys as soon as it opens
        QVERIFY(App::evalIn(dialog, "footer.standardButton(0x10000).focus").toBool());
        QVERIFY(!App::evalIn(dialog, "footer.standardButton(0x4000).focus").toBool());
    }

    void answersReachTheAccount()
    {
        App app;
        pages()["merge-questions"](app);
        app.press("keep0");
        app.press("drop2");
        QVERIFY(app.calls().contains("answer q true"));
        QVERIFY(app.calls().contains("answer s false"));
    }

    void everyCodeHasAText_data()
    {
        QTest::addColumn<QString>("code");
        for (const char* code : { "bad_words", "wrong_words", "bad_code", "offline", "no_answer", "limited", "no_mailbox", "internet_off", "busy", "joining", "unavailable", "damaged",
                                  "no_account", "has_account", "rejoin", "maybe_removed", "merge_first", "list_changed", "version_limit", "this_device", "unknown_device", "too_large", "full",
                                  "newer_format", "not_saved", "no_memory", "join_ended", "nothing_to_merge", "no_match", "undecided", "refused", "malformed", "unreadable" }) {
            QTest::newRow(code) << code;
        }
    }

    void everyCodeHasAText()
    {
        QFETCH(QString, code);
        App app;
        app.finish(code);
        QTRY_VERIFY(!app.message().isEmpty());
        QVERIFY2(!app.message().contains('(' + code + ')'), qPrintable(app.message()));
    }

    void listOfAnotherAccountNamesOnlyComputersToRemove()
    {
        App app;
        QVariantList computers { QVariantMap { { "key", "c" }, { "name", "Attic" }, { "removed", true }, { "code", "conflict" } } };
        app.account->setProperty("conflictWith", QStringList({ "Attic", "Office" }));
        app.account->setProperty("unconfirmed", computers);
        app.finish("no_match");
        QTRY_VERIFY(app.message().endsWith("type the old and the new ones."));
        app.closeMessage();

        computers.append(QVariantMap { { "key", "d" }, { "name", "Office" }, { "removed", false }, { "code", "conflict" } });
        app.account->setProperty("unconfirmed", computers);
        app.finish("no_match");
        QTRY_VERIFY(app.message().endsWith("Remove it: Office"));
    }

    void everyFailedJoinHasAText()
    {
        App app;
        app.openPage();
        QSet<QString> texts;
        const QStringList reasons { "expired", "interrupted", "check_device", "account_changed", "used_key", "nobody", "no_answer", "no_mailbox", "not_saved" };
        for (const QString& reason : reasons) {
            const QString text = App::evalIn(app.page(), "failure('" + reason + "')").toString();
            QVERIFY2(!text.contains('(' + reason + ')'), qPrintable(text));
            texts.insert(text);
        }
        QCOMPARE(texts.size(), reasons.size());
    }

    void whatThePersonDidNeedsNoMessage()
    {
        App app;
        app.finish("");
        app.finish("cancelled");
        QVERIFY(app.message().isEmpty());
    }

    void newsWaitForTheSheetAndForEachOther()
    {
        App app;
        app.makeSheet("");
        app.finish("offline");
        app.account->setProperty("notices", QVariantList { notice("added", "Tablet <b>x</b>", "client"), notice("added", "Attic", "host") });
        app.settle();
        QVERIFY(app.message().isEmpty() && app.notice().isEmpty());

        app.press("codeNext");
        QTRY_VERIFY(!app.message().isEmpty());
        QVERIFY(app.notice().isEmpty());
        app.closeMessage();
        QTRY_VERIFY(app.notice().contains("\"Tablet <b>x</b>\""));
        app.press("noticeButton");
        QTRY_VERIFY(app.notice().contains("\"Attic\""));
    }

    void removalOfThisDeviceIsTold()
    {
        App app;
        app.makeSheet(WORDS);
        app.account->setProperty("notices", QVariantList { QVariantMap { { "what", "removed" } } });
        QMetaObject::invokeMethod(app.account, "removed");
        QTRY_VERIFY(app.notice().contains("was removed"));
        QVERIFY(!app.sheet()->property("visible").toBool());
    }

    // The real account, which asks nobody for this
    void realAccountIsCreatedAndConfirmed()
    {
        const QJsonObject list = QJsonDocument::fromJson(vectors("list")["lists"].toObject()["V6"].toString().toUtf8()).object();
        Account::Config config;
        config.mailbox = QUrl("http://127.0.0.1:1");
        config.certificate = QByteArray::fromBase64(list["devices"].toArray()[0].toObject()["certificate"].toString().toLatin1());
        config.name = "Laptop";
        config.sheets = m_Dir.path();
        Account account(config);
        QQmlEngine::setObjectOwnership(&account, QQmlEngine::CppOwnership);
        App app(&account);
        app.openPage();
        app.press("create");
        QTRY_VERIFY_WITH_TIMEOUT(app.sheet()->property("opened").toBool(), 60000);
        const QString words = app.sheet()->property("words").toString();
        QCOMPARE(words.split(' ').size(), 5);
        QCOMPARE(account.unsavedCode(), app.sheet()->property("code").toString());
        app.press("wordsNext");
        App::evalIn(app.sheet(), "sheetDialog.saveTo(account.sheetFile())");
        QFile file(app.sheet()->property("path").toString());
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString saved = QString::fromUtf8(file.readAll());
        QVERIFY(saved.contains(account.unsavedCode()));
        for (const QString& word : words.split(' ')) {
            QVERIFY(!saved.contains(QRegularExpression("\\b" + word + "\\b.*\\b" + words.split(' ').last() + "\\b")));
        }
        app.press("codeNext");
        app.type("firstWord", App::evalIn(app.sheet(), "sheetDialog.words.split(' ')[sheetDialog.asked[0]]").toString());
        app.type("secondWord", App::evalIn(app.sheet(), "sheetDialog.words.split(' ')[sheetDialog.asked[1]]").toString());
        app.press("checkButton");
        QTRY_VERIFY(!app.sheet()->property("visible").toBool());
        QCOMPARE(account.unsavedCode(), QString());
        QVERIFY(app.item("add"));
    }

    void standInHasWhatInviteHas()
    {
        App app;
        const QMetaObject& real = Invite::staticMetaObject;
        for (int i = real.propertyOffset(); i < real.propertyCount(); i++) {
            QVERIFY2(s_StandIns["Invite"]->metaObject()->indexOfProperty(real.property(i).name()) >= 0, real.property(i).name());
        }
    }

    void openedLinkOnlyShowsTheInvitation()
    {
        App app;
        invited(app);
        QCOMPARE(inviteCalls(), QStringList { QString("take ") + LINK });
        QCOMPARE(s_StandIns["InviteOpener"]->property("code").toString(), QString());
    }

    void keyForSomethingElseAsksForNothing()
    {
        App app;
        invited(app);
        app.key(Qt::Key_Return);
        app.key(Qt::Key_Space);
        QVERIFY(!inviteCalls().contains("ask"));
    }

    void askButtonAsks()
    {
        App app;
        invited(app);
        app.press("inviteAsk");
        QCOMPARE(inviteCalls().last(), "ask");
    }

    void numberTakesTheFocus()
    {
        App app;
        invited(app, "asking");
        s_StandIns["Invite"]->setProperty("number", "0429");
        app.settle();
        QCOMPARE(app.window->activeFocusItem(), app.item("inviteNumber"));
        QCOMPARE(app.item("inviteNumber")->property("text").toString(), "0429");
    }

    void onlyWorkIsShownAsWork()
    {
        App app;
        invited(app);
        QVERIFY(!app.item("inviteBusy"));
        app.press("inviteAsk");
        QVERIFY(app.item("inviteBusy"));
    }

    void escapeStopsAsking()
    {
        App app;
        invited(app, "asking", "0429");
        app.key(Qt::Key_Escape);
        QTRY_VERIFY(!inviteDialog(app)->property("visible").toBool());
        QTRY_COMPARE(inviteCalls().last(), "leave");
    }

    void nextLinkWaitsForTheRequest()
    {
        App app;
        invited(app, "asking", "0429");
        s_StandIns["InviteOpener"]->setProperty("code", "remote-ultra:invite/y");
        app.settle();
        QCOMPARE(inviteCalls().size(), 1);
        app.press("inviteClose");
        QTRY_COMPARE(inviteCalls().last(), "take remote-ultra:invite/y");
    }

    void nextLinkWaitsUntilTheResultIsClosed()
    {
        App app;
        invited(app, "refused");
        s_StandIns["InviteOpener"]->setProperty("code", "remote-ultra:invite/y");
        app.settle();
        QCOMPARE(inviteCalls().size(), 1);
        app.press("inviteClose");
        QTRY_COMPARE(inviteCalls().last(), "take remote-ultra:invite/y");
    }

    void namesAreShownAsPlainText()
    {
        const QString name = "<img src='x'>";
        App app;
        auto row = new QStandardItem;
        row->setData(name, Qt::DisplayRole);
        app.page()->findChild<FakeComputers*>()->appendRow(row);
        app.settle();
        QObject* tip = app.eval("ToolTip.toolTip").value<QObject*>();
        tip->setProperty("text", name);
        QCOMPARE(App::evalIn(tip, "contentItem.textFormat").toInt(), int(Qt::PlainText));

        const auto plain = [&](const char* where) {
            QQuickItem* text = App::find(app.root(), [&](QQuickItem* item) {
                return item->isVisible() && item->inherits("QQuickText") && item->property("text").toString().contains(name);
            });
            QVERIFY2(text, where);
            QCOMPARE(text->property("textFormat").toInt(), int(Qt::PlainText));
        };
        plain("list");
        // As PcView.qml does. Not a page with a title of its own, which Qt 6.4 keeps
        app.eval("stackView.push(Qt.createComponent('qrc:/gui/AppView.qml'), { objectName: \"" + name + "\" })");
        app.settle();
        plain("title");
        app.eval("stackView.push('qrc:/gui/QuitSegue.qml', { appName: \"" + name + "\" })");
        app.settle();
        plain("app");
    }

    void linkWaitsForTheEndOfAStream()
    {
        App app;
        app.eval("toolBar.visible = false");
        s_StandIns["InviteOpener"]->setProperty("code", LINK);
        app.settle();
        QCOMPARE(inviteCalls(), QStringList());
        app.eval("toolBar.visible = true");
        app.settle();
        QCOMPARE(inviteCalls().size(), 1);
    }

    void pastedLinkIsAnInvitation()
    {
        App app;
        s_StandIns["ComputerManager"]->setProperty("added", QString());
        addPc(app, LINK);
        QTRY_VERIFY(inviteDialog(app)->property("opened").toBool());
        QCOMPARE(s_StandIns["ComputerManager"]->property("added").toString(), QString());
    }

    void typedAddressIsAComputer()
    {
        App app;
        addPc(app, "192.168.0.10");
        QCOMPARE(s_StandIns["ComputerManager"]->property("added").toString(), "192.168.0.10");
        QVERIFY(!inviteDialog(app)->property("visible").toBool());
    }

    void withoutInvitationsAddingAComputerIsAsBefore()
    {
        App app;
        s_StandIns["Invite"]->setProperty("available", false);
        app.eval("addPcDialog.open()");
        app.settle();
        QCOMPARE(app.eval("addPcDialog.label").toString(), "Enter the IP address of your host PC:");
        app.eval("addPcDialog.close()");
        addPc(app, LINK);
        QCOMPARE(s_StandIns["ComputerManager"]->property("added").toString(), LINK);
    }
};

REGISTER_TEST(TestAccountPages)
#include "tst_accountpages.moc"
