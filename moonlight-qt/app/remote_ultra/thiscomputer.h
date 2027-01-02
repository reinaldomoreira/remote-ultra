#pragma once

#include "hostcontrol.h"
#include "hostlink.h"

#include <QDeadlineTimer>
#include <QObject>
#include <QTimer>
#include <QVariantList>

#include <functional>

// What ThisComputer needs from the system, for the tests to replace
struct HostActions
{
    std::function<HostControl::Status()> status = HostControl::status;
    std::function<bool()> isStockActive = HostControl::isStockActive;
    std::function<HostControl::Result(bool, const QByteArray&)> turnOn = HostControl::turnOn;
    std::function<HostControl::Result()> turnOff = HostControl::turnOff;
    std::function<HostControl::Result(const QByteArray&)> allow = HostControl::allow;
#ifdef Q_OS_WIN32
    bool asksToAllow = true; // an administrator has to agree
#else
    bool asksToAllow = false;
#endif
    int startTimeoutMs = 60000;
};

// The host on this computer, for QML: on or off, who may control it and who asks to
class ThisComputer : public QObject
{
    Q_OBJECT
    // unavailable, off, starting, on, needsApproval (macOS) or noAnswer
    Q_PROPERTY(QString state READ state NOTIFY changed)
    // Whether the host starts by itself: yes, no, or needsApproval (macOS). One that runs may not
    Q_PROPERTY(QString startsItself READ startsItself NOTIFY changed)
    // Whether the host lets this app manage it. Known once it answered
    Q_PROPERTY(bool allowed READ allowed NOTIFY changed)
    Q_PROPERTY(bool asksToAllow READ asksToAllow CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    // A stream runs: its user could approve devices or choose a password with injected input, so nobody can
    Q_PROPERTY(bool streaming READ streaming NOTIFY changed)
    Q_PROPERTY(QVariantList pairings READ pairings NOTIFY changed)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY changed)
    // Of the web page. Empty while it has no password
    Q_PROPERTY(QString username READ username NOTIFY changed)

public:
    ThisComputer(const QString& dataDir, const HostActions& actions, QObject* parent = nullptr);

    static void registerType();

    // A name from another device, without what can't be seen or turns the text around it
    static QString displayName(const QString& name);

    QString state() const { return m_State; }
    QString startsItself() const { return m_StartsItself; }
    bool allowed() const { return m_Allowed; }
    bool asksToAllow() const { return m_Actions.asksToAllow; }
    bool busy() const { return m_Busy; }
    bool streaming() const { return m_Streaming; }
    QVariantList pairings() const { return m_Pairings; }
    QVariantList devices() const { return m_Devices; }
    QString username() const { return m_Username; }

    // Keeps everything up to date while the page is in sight
    Q_INVOKABLE void watch(bool on);

    Q_INVOKABLE void turnOn(bool replaceStock);
    Q_INVOKABLE void turnOff();
    Q_INVOKABLE void allow();
    Q_INVOKABLE void openApproval();

    // access: view, gamepad or full. seconds: 0 = no end
    Q_INVOKABLE void approve(const QString& id, const QString& pin, const QString& name, const QString& access, int seconds);
    Q_INVOKABLE void refuse(const QString& id);
    Q_INVOKABLE void remove(const QString& uuid);
    Q_INVOKABLE void setPassword(const QString& user, const QString& password);
    Q_INVOKABLE void openWebPage();

signals:
    void changed();
    void stockFound();
    void approved(bool ok);
    void passwordSet(bool ok);
    // reason: turnOn, notRestored, notCopied, or empty for anything else
    void failed(const QString& reason);

private:
    using Done = std::function<void(int status, const QJsonObject& answer)>;

    void refresh();
    void showLocal(const HostControl::Status& status);
    void askHost();
    void setState(const QString& state);
    void forget();
    void setBusy(bool busy);

    // problem: what failed() says if the action fails for no reason of its own
    void work(std::function<HostControl::Result()> action, std::function<void()> done, const QString& problem = QString());
    // Lets the host know this app first where that needs no question
    void ask(const QByteArray& verb, const QString& path, const QJsonObject& body, Done done);
    void noteConflict(int status);
    void change(const QByteArray& verb, const QString& path, const QJsonObject& body, Done done);

    const HostActions m_Actions;
    HostLink m_Link;
    QTimer m_Timer;
    QDeadlineTimer m_Starting; // over, unless the host was just turned on
    int m_Refresh = 0; // its number. Another one means that what was asked no longer counts
    bool m_Refreshing = false;
    bool m_Refused = false; // the host doesn't know the key. It is not sent again until an administrator agreed

    QString m_State = "unavailable";
    QString m_StartsItself = "no";
    bool m_Allowed = false;
    bool m_Busy = false;
    bool m_Streaming = false;
    QVariantList m_Pairings;
    QVariantList m_Devices;
    QString m_Username;
};
