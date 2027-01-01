#include "thiscomputer.h"

#include <QDesktopServices>
#include <QJsonArray>
#include <QThread>
#include <QtQml>

#include <memory>
#include <utility>

#define REFRESH_INTERVAL_MS 2000
#define MAX_NAME_LENGTH 40 // as in the host's own window. The host takes 128 bytes

// Runs work on a thread of its own, then done on the receiver's, if it still exists
template<typename Work, typename Finish>
static void runApart(QObject* receiver, Work work, Finish done)
{
    auto result = std::make_shared<decltype(work())>();
    QThread* thread = QThread::create([result, work = std::move(work)] { *result = work(); });
    QObject::connect(thread, &QThread::finished, receiver, [result, done = std::move(done)] { done(*result); });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

ThisComputer::ThisComputer(const QString& dataDir, const HostActions& actions, QObject* parent)
    : QObject(parent),
      m_Actions(actions),
      m_Link(dataDir)
{
    m_Timer.setInterval(REFRESH_INTERVAL_MS);
    connect(&m_Timer, &QTimer::timeout, this, &ThisComputer::refresh);
    refresh(); // whether there is a host at all
}

void ThisComputer::registerType()
{
    qmlRegisterSingletonType<ThisComputer>("ThisComputer", 1, 0, "ThisComputer",
                                           [](QQmlEngine*, QJSEngine*) -> QObject* {
                                               return new ThisComputer(HostControl::dataDir(), HostActions());
                                           });
}

QString ThisComputer::displayName(const QString& name)
{
    QString clean;
    for (const QChar character : name) {
        if (character.isPrint()) { // not for direction overrides, invisible characters and surrogates
            clean += character;
        }
    }
    clean = clean.simplified().left(MAX_NAME_LENGTH).trimmed();
    return clean.isEmpty() ? tr("Unnamed device") : clean;
}

void ThisComputer::watch(bool on)
{
    if (on) {
        m_Timer.start();
        refresh();
    }
    else {
        m_Timer.stop();
    }
}

void ThisComputer::refresh()
{
    if (m_Busy || m_Refreshing) {
        return;
    }
    m_Refreshing = true;
    runApart(this, m_Actions.status, [this, number = ++m_Refresh](const HostControl::Status& status) {
        if (number == m_Refresh) {
            showLocal(status);
        }
    });
}

// What the system knows about the host
void ThisComputer::showLocal(const HostControl::Status& status)
{
    const auto [state, running] = status;
    const QString startsItself = state == HostToggle::State::On ? "yes" : state == HostToggle::State::NeedsApproval ? "needsApproval" : "no";
    if (m_StartsItself != startsItself) {
        m_StartsItself = startsItself;
        emit changed();
    }

    // One that was started by hand can be used too, and the person must be able to stop it here
    if (state == HostToggle::State::Unavailable || (state != HostToggle::State::On && !running)) {
        m_Starting = QDeadlineTimer();
        forget();
        setState(state == HostToggle::State::Unavailable ? "unavailable" :
                 state == HostToggle::State::NeedsApproval ? "needsApproval" : "off");
        m_Refreshing = false;
        return;
    }

    if (!m_Starting.hasExpired()) {
        setState("starting");
    }
    else if (m_State != "noAnswer") {
        setState("on");
    }
    if (m_Timer.isActive()) {
        askHost();
    }
    else {
        m_Refreshing = false; // the host is left alone until someone opens the page
    }
}

void ThisComputer::askHost()
{
    if (m_Refused) {
        m_Starting = QDeadlineTimer();
        forget();
        setState("on");
        m_Refreshing = false;
        return;
    }
    const int number = m_Refresh;
    ask("GET", "/api/remote-ultra/password", {}, [this, number](int status, const QJsonObject& answer) {
        if (number != m_Refresh) {
            return;
        }
        if (status != 200) {
            if (m_Refused) {
                askHost();
                return;
            }
            forget();
            if (m_Starting.hasExpired()) {
                setState("noAnswer");
            }
            m_Refreshing = false;
            return;
        }

        m_Starting = QDeadlineTimer();
        m_Allowed = true;
        m_Streaming = answer["streaming"].toBool();
        m_Username = answer["username"].toString();
        m_State = "on";
        emit changed();

        ask("GET", "/api/pin", {}, [this, number](int status, const QJsonObject& answer) {
            if (number != m_Refresh) {
                return;
            }
            if (status == 200) {
                QVariantList pairings;
                for (const QJsonValue& value : answer["pairings"].toArray()) {
                    QVariantMap pairing = value.toObject().toVariantMap();
                    pairing["name"] = displayName(pairing["name"].toString());
                    const QString pairedAs = pairing.take("paired_as").toString();
                    pairing["pairedAs"] = pairedAs.isEmpty() ? pairedAs : displayName(pairedAs);
                    pairings.append(pairing);
                }
                if (std::exchange(m_Pairings, pairings) != pairings) {
                    emit changed();
                }
            }

            ask("GET", "/api/clients/list", {}, [this, number](int status, const QJsonObject& answer) {
                if (number != m_Refresh) {
                    return;
                }
                if (status == 200) {
                    QVariantList devices;
                    for (const QJsonValue& value : answer["named_certs"].toArray()) {
                        QVariantMap device = value.toObject().toVariantMap();
                        device["name"] = displayName(device["name"].toString());
                        devices.append(device);
                    }
                    if (std::exchange(m_Devices, devices) != devices) {
                        emit changed();
                    }
                }
                m_Refreshing = false;
            });
        });
    });
}

void ThisComputer::setState(const QString& state)
{
    if (m_State != state) {
        m_State = state;
        emit changed();
    }
}

// What only the host can tell
void ThisComputer::forget()
{
    if (m_Allowed) {
        m_Allowed = false;
        m_Streaming = false;
        m_Username.clear();
        m_Pairings.clear();
        m_Devices.clear();
        emit changed();
    }
}

void ThisComputer::setBusy(bool busy)
{
    m_Busy = busy;
    m_Refresh++; // what was asked before the change no longer counts
    m_Refreshing = false;
    emit changed();
}

void ThisComputer::work(std::function<HostControl::Result()> action, std::function<void()> done, const QString& problem)
{
    if (m_Busy) {
        return;
    }
    setBusy(true);
    runApart(this, std::move(action), [this, done = std::move(done), problem](HostControl::Result result) {
        if (result == HostControl::Result::Done) {
            done();
        }
        setBusy(false);
        if (result == HostControl::Result::StockInTheWay) {
            emit stockFound();
        }
        else if (result == HostControl::Result::Failed) {
            emit failed(problem);
        }
        else if (result == HostControl::Result::NotRestored) {
            emit failed("notRestored");
        }
        else if (result == HostControl::Result::NotCopied) {
            emit failed("notCopied");
        }
        refresh();
    });
}

void ThisComputer::turnOn(bool replaceStock)
{
    if (m_Busy) {
        return;
    }
    setState("starting"); // it can take minutes
    work([actions = m_Actions, replaceStock, hash = m_Link.keyHash()] {
        // Known without an administrator
        return !replaceStock && actions.isStockActive() ? HostControl::Result::StockInTheWay : actions.turnOn(replaceStock, hash);
    }, [this] {
        m_Starting.setRemainingTime(m_Actions.startTimeoutMs);
        m_Refused = false;
    }, "turnOn");
}

void ThisComputer::turnOff()
{
    work(m_Actions.turnOff, [this] {
        m_Starting = QDeadlineTimer();
        forget();
        setState("off");
    });
}

void ThisComputer::allow()
{
    work([actions = m_Actions, hash = m_Link.keyHash()] { return actions.allow(hash); }, [this] { m_Refused = false; });
}

void ThisComputer::openApproval()
{
#ifdef Q_OS_DARWIN
    HostToggle::openSettings();
#endif
}

void ThisComputer::ask(const QByteArray& verb, const QString& path, const QJsonObject& body, Done done)
{
    m_Link.request(verb, path, body, [this, verb, path, body, done](int status, const QJsonObject& answer) {
        if (status != 401 || m_Actions.asksToAllow) {
            m_Refused = m_Refused || status == 401;
            done(status, answer);
            return;
        }
        runApart(this, [actions = m_Actions, hash = m_Link.keyHash()] { return actions.allow(hash); },
                 [this, verb, path, body, done](HostControl::Result) { m_Link.request(verb, path, body, done); });
    });
}

void ThisComputer::change(const QByteArray& verb, const QString& path, const QJsonObject& body, Done done)
{
    if (m_Busy) {
        return;
    }
    setBusy(true);
    ask(verb, path, body, [this, done = std::move(done)](int status, const QJsonObject& answer) {
        setBusy(false);
        done(status, answer);
        refresh();
    });
}

// The host refuses this while a stream runs, and one started since the last look
void ThisComputer::noteConflict(int status)
{
    if (status == 409) {
        m_Streaming = true;
        emit changed();
    }
}

void ThisComputer::approve(const QString& id, const QString& pin, const QString& name, const QString& access, int seconds)
{
    change("POST", "/api/pin", { { "pairing_id", id }, { "pin", pin }, { "name", name }, { "access", access }, { "expires_in", seconds } },
           [this](int status, const QJsonObject& answer) {
        noteConflict(status);
        emit approved(status == 200 && answer["status"].toBool());
    });
}

void ThisComputer::refuse(const QString& id)
{
    // One that had already ended is gone as well
    change("DELETE", "/api/pin", { { "pairing_id", id } }, [this](int status, const QJsonObject&) {
        if (status != 200) {
            emit failed(QString());
        }
    });
}

void ThisComputer::remove(const QString& uuid)
{
    change("POST", "/api/clients/unpair", { { "uuid", uuid } }, [this](int status, const QJsonObject& answer) {
        if (status != 200 || !answer["status"].toBool()) {
            emit failed(QString());
        }
    });
}

void ThisComputer::setPassword(const QString& user, const QString& password)
{
    change("POST", "/api/remote-ultra/password", { { "username", user }, { "password", password } },
           [this](int status, const QJsonObject& answer) {
        noteConflict(status);
        emit passwordSet(status == 200 && answer["status"].toBool());
    });
}

void ThisComputer::openWebPage()
{
    const QUrl page = m_Link.webPage();
    if (page.isEmpty() || !QDesktopServices::openUrl(page)) {
        emit failed(QString());
    }
}
