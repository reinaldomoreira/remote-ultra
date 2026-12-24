#include "invite.h"
#include "brand.h"
#include "connectionpath.h"
#include "internet.h"
#include "invitelink.h"
#include "launcher.h"

#include <QTimer>

using namespace AccountFormat;

#define INTERVAL_SECONDS 5
#define SILENT_SECONDS 20
#define GIVE_UP_SECONDS 330 // the host itself waits 300 s

template<typename Function> auto Invite::guarded(Function function)
{
    return [this, generation = m_Generation, function = std::move(function)](const auto&... arguments) {
        if (generation == m_Generation) {
            function(arguments...);
        }
    };
}

Invite::Invite(const Config& config, QObject* parent)
    : QObject(parent),
      m_Config(config),
      m_Mailbox(config.mailbox)
{
    m_Config.name = fitName(m_Config.name);
    if (!m_Config.post) {
        m_Config.post = [this](const QString& topic, const QByteArray& envelope, std::function<void(int, const QByteArray&)> done) {
            m_Mailbox.post(topic, envelope, std::move(done));
        };
    }
    if (!m_Config.wait) {
        m_Config.wait = [this](int ms, std::function<void()> then) {
            QTimer::singleShot(ms, Qt::PreciseTimer, this, std::move(then));
        };
    }
}

bool Invite::available() const
{
    // The windows of this app that only stream leave it to the one that opened them
    return m_Config.hasPage && !m_Config.mailbox.isEmpty() && !Launcher::isLaunchedProcess();
}

bool Invite::take(const QString& text)
{
    if (!available()) {
        return false;
    }
    const QString code = InviteOpener::parse(text);
    if (code.isEmpty() && !text.contains("/invite/#") && !text.trimmed().startsWith(Brand::value("scheme") + ':')) {
        return false; // the address of a computer
    }

    leave();
    try {
        m_Session.code = readInvite(code);
        setState("ready");
    } catch (const Refusal& refusal) {
        setState(refusal.code);
    }
    return true;
}

void Invite::ask()
{
    if (m_Session.code.isEmpty() || m_State == "asking") {
        return;
    }
    m_Generation++;
    m_Answered = false;
    m_Session = { m_Session.code, {}, randomBytes(32), {}, false };
    m_Session.ask = write({ { "type", "ask" }, { "id", hex(randomBytes(16)) }, { "commit", inviteCommit(m_Session.nonce) }, { "name", m_Config.name },
                            { "certificate", QString::fromLatin1(m_Config.certificate.toBase64()) } });
    m_Config.wait(GIVE_UP_SECONDS * 1000, guarded([this]() {
        end(!m_Number.isEmpty() ? "gave_up" : m_Answered ? "offline" : "no_mailbox");
    }));
    m_Config.wait(SILENT_SECONDS * 1000, guarded([this]() {
        m_Silent = !m_Answered;
        emit changed();
    }));
    setState("asking");
    send(true);
}

void Invite::leave()
{
    m_Generation++;
    m_Session = {};
    m_Name.clear();
    m_Reason.clear();
    setState("none");
}

// Repeats itself until the request ends
void Invite::send(bool first)
{
    if (!Internet::allowed()) {
        end("internet_off");
        return;
    }
    const QByteArray text = m_Session.waiting.isEmpty() ? m_Session.ask
        : write({ { "type", "open" }, { "id", parse(m_Session.ask)["id"] }, { "nonce", hex(m_Session.nonce) } });
    const InviteKeys keys = inviteKeys(m_Session.code);
    m_Config.post(keys.topic, sealShared(INVITE, keys.request, text), guarded([this, first](int status, const QByteArray& body) {
        if (status != 0 && !m_Answered) {
            m_Answered = true;
            m_Silent = false;
            emit changed();
        }
        if (status == 404 && first) {
            end("offline"); // the link is over, or the computer is off
            return;
        }
        const int generation = m_Generation;
        const bool opened = !m_Session.waiting.isEmpty();
        if (status == 200) {
            receive(body);
            if (generation != m_Generation) {
                return;
            }
        }
        if (!opened && !m_Session.waiting.isEmpty()) {
            send(false); // the owner sees the request only once it is opened
            return;
        }
        const int seconds = status == 429 ? qBound(INTERVAL_SECONDS, body.toInt(), GIVE_UP_SECONDS) : INTERVAL_SECONDS;
        m_Config.wait(seconds * 1000, guarded([this]() { send(false); }));
    }));
}

void Invite::receive(const QByteArray& envelope)
{
    InviteStep step;
    try {
        step = m_Session.receive(envelope);
    } catch (const Refusal&) {
        return; // not from the computer, or not for this request
    }
    if (step.code == "approved") {
        connectTo(step);
    }
    else if (step.code != "waiting") {
        end(step.code);
    }
    else if (m_Number != step.check) {
        m_Number = step.check;
        emit changed();
    }
}

void Invite::connectTo(const InviteStep& approved)
{
    m_Generation++;
    m_Session = {};
    const QSslCertificate certificate(QByteArray::fromBase64(approved.certificate.toLatin1()), QSsl::Der);
    if (!certificate.isSelfSigned()) {
        setState("ended"); // only such a certificate identifies a computer by itself
        return;
    }
    m_Name = approved.name;
    m_Reason = ConnectionPath { ConnectionPath::Kind::NotReachable, {} }.explanation(approved.network);
    QList<NvAddress> addresses;
    for (const Address& address : approved.addresses) {
        addresses.append(NvAddress(address.ip, address.port));
    }
    if (addresses.isEmpty()) {
        setState("no_address");
        return;
    }

    const bool added = m_Config.addHost(certificate, m_Name, addresses, guarded([this](bool reached) {
        setState(reached ? "connected" : "unreachable");
    }));
    setState(added ? "connecting" : "other_certificate");
}

// The invitation stays, so that the person can ask again
void Invite::end(const QString& state)
{
    m_Generation++;
    setState(state);
}

void Invite::setState(const QString& state)
{
    m_State = state;
    m_Number.clear();
    m_Silent = false;
    emit changed();
}
