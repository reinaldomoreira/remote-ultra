#include "tunnelpath.h"
#include "backend/nvcomputer.h"
#include "internet.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHostInfo>
#include <QMutex>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>

#include <openssl/crypto.h>

#include <algorithm>

using namespace AccountFormat;

#define RETRY_SECONDS 60
#define RESOLVE_TIMEOUT_MS 1000

static const QString LOCAL_ADDRESS = QStringLiteral("127.0.0.1");

struct TunnelPath::Attempt
{
    QJsonObject host;
    QSslCertificate certificate;
    Secret device;
    Secret key; // of this tunnel only
    int listVersion;
    std::shared_ptr<tunnel::Tunnel> tunnel;
};

namespace
{
struct Local
{
    QSslCertificate certificate;
    tunnel::Ports ports {};
    std::shared_ptr<tunnel::Tunnel> tunnel; // empty once it ended
    tunnel::End end = tunnel::End::none;
};

QMutex s_Lock;
QHash<QString, Local> s_Opened; // by the host's key. One that ended stays until the next: the computer still has its address
QSet<QSslCertificate> s_Refused;
TunnelPath* s_Instance = nullptr;

// The caller has the lock
const Local* find(const QString& address, tunnel::Service service, quint16 port)
{
    if (address == LOCAL_ADDRESS && port != 0) {
        for (const Local& opened : std::as_const(s_Opened)) {
            if (opened.ports[service] == port) {
                return &opened;
            }
        }
    }
    return nullptr;
}

struct Theirs
{
    QByteArray key;
    std::vector<tunnel::Address> candidates;
};

// What a host answers. Nothing if it has no tunnel to offer or a field is wrong. The library leaves out addresses that are not public
std::optional<Theirs> readTunnel(const QJsonValue& tunnel)
{
    const QJsonArray candidates = tunnel["candidates"].toArray();
    if (!isHex(tunnel["key"], 32) || candidates.isEmpty() || candidates.size() > int(tunnel::max_candidates)) {
        return std::nullopt;
    }
    Theirs theirs { raw(tunnel["key"].toString()), {} };
    for (const QJsonValue& candidate : candidates) {
        const QString ip = candidate["ip"].toString();
        const int port = candidate["port"].toInt();
        if (QHostAddress(ip).isNull() || port < 1 || port > 65535) {
            return std::nullopt;
        }
        theirs.candidates.push_back({ ip.toStdString(), quint16(port) });
    }
    return theirs;
}

struct Saved
{
    Secret device;
    QJsonObject list;
};

// Only reads it: the object Account of the main window looks after it
std::optional<Saved> readAccount(const QString& setting)
{
    const Secret saved = QSettings().value(setting).toByteArray();
    try {
        const QJsonObject from = saved.isEmpty() ? QJsonObject() : parse(saved);
        const auto list = readSigned(from);
        if (list && isHex(from["device"], 32)) {
            return Saved { raw(from["device"].toString()), readList(list->list) };
        }
    } catch (const Refusal&) {
    }
    return std::nullopt;
}

QSslCertificate certificateOf(const QJsonObject& host)
{
    return QSslCertificate(QByteArray::fromBase64(host["certificate"].toString().toLatin1()), QSsl::Der);
}

const QRegularExpression& stunServer()
{
    static const QRegularExpression server("\\A([a-z0-9.-]+):([0-9]{1,5})\\z");
    return server;
}
}

TunnelPath::TunnelPath(const Config& config, QObject* parent)
    : QObject(parent),
      m_Config([&]() {
          Config complete = config;
          if (!complete.now) {
              complete.now = [] { return QDateTime::currentSecsSinceEpoch(); };
          }
          if (!complete.steady) {
              QElapsedTimer timer;
              timer.start();
              complete.steady = [timer] { return timer.elapsed() / 1000; };
          }
          return complete;
      }()),
      m_Mailbox(std::make_unique<MailboxClient>(config.mailbox))
{
    s_Instance = this;
}

TunnelPath::~TunnelPath()
{
    s_Instance = nullptr;
    m_Pool.waitForDone();
    QHash<QString, Local> opened;
    {
        QMutexLocker lock(&s_Lock);
        opened.swap(s_Opened);
        s_Refused.clear();
    }
    // Here, while their threads can still call this object
    opened.clear();
    m_Open.clear();
    m_Attempts.clear();
}

void TunnelPath::closeAll()
{
    m_Mailbox = std::make_unique<MailboxClient>(m_Config.mailbox); // drops the requests
    m_Waiting.clear();
    for (const auto& attempt : m_Attempts.values()) {
        attempt->key = Secret();
        attempt->device = Secret();
        drop(attempt);
    }
    for (const auto& attempt : m_Open.values()) {
        changed(attempt, tunnel::State::ended, tunnel::End::closed);
    }
    QMutexLocker lock(&s_Lock);
    s_Refused.clear();
}

void TunnelPath::internetChanged()
{
    if (!Internet::allowed()) {
        closeAll();
    }
}

// False once closeAll() dropped it
bool TunnelPath::isCurrent(const std::shared_ptr<Attempt>& attempt) const
{
    return m_Attempts.value(attempt->host["key"].toString()) == attempt;
}

// MailboxClient::address() allows such an address only on this computer
bool TunnelPath::isTest() const
{
    return m_Config.mailbox.scheme() == "http";
}

void TunnelPath::open(const QSslCertificate& certificate)
{
    const auto online = m_Config.isOnline(certificate);
    if (!online) {
        m_Waiting.insert(certificate);
        return;
    }
    m_Waiting.remove(certificate);
    const auto account = *online ? std::nullopt : readAccount(m_Config.setting);
    if (!account) {
        return;
    }
    for (const QJsonObject& host : devicesOf(account->list, "host")) {
        if (certificateOf(host) == certificate) {
            begin(account->device, account->list, host);
        }
    }
}

void TunnelPath::wentOffline(const QSslCertificate& certificate)
{
    if (m_Waiting.contains(certificate)) {
        open(certificate);
    }
}

void TunnelPath::openAgain(const QByteArray& computers)
{
    const auto account = readAccount(m_Config.setting);
    if (!account || computers.isEmpty()) {
        return;
    }
    const QByteArrayList wanted = computers.split(',');
    for (const QJsonObject& host : devicesOf(account->list, "host")) {
        // Without waiting for its other addresses: they didn't answer the process before, and the time is limited
        if (wanted.contains(fingerprint(host["certificate"].toString()).toLatin1()) && !m_Config.isOnline(certificateOf(host)).value_or(false)) {
            begin(account->device, account->list, host);
        }
    }
    // A lost stream is looked for longer than one attempt takes, and the network may come back meanwhile
    QTimer::singleShot((RETRY_SECONDS + 1) * 1000, this, [this, computers]() { openAgain(computers); });
}

void TunnelPath::begin(const Secret& device, const QJsonObject& list, const QJsonObject& host)
{
    const QString key = host["key"].toString();
    const auto last = m_Tried.constFind(key);
    if (m_Config.mailbox.isEmpty() || (!isTest() && !stunServer().match(m_Config.stun).hasMatch()) || !Internet::allowed() ||
            m_Attempts.contains(key) || (last != m_Tried.constEnd() && m_Config.steady() - *last < RETRY_SECONDS)) {
        return;
    }
    const QSslCertificate certificate = certificateOf(host);
    {
        QMutexLocker lock(&s_Lock);
        const auto opened = s_Opened.constFind(key);
        if (opened != s_Opened.constEnd() && opened->tunnel && opened->tunnel->state() == tunnel::State::open) {
            return;
        }
        s_Refused.remove(certificate);
    }
    m_Tried[key] = m_Config.steady();

    const auto attempt = std::make_shared<Attempt>(Attempt { host, certificate, device, randomBytes(32), list["version"].toInt(), nullptr });
    m_Attempts[key] = attempt;
    if (isTest()) {
        prepare(attempt, {});
    }
    else {
        resolve([this, attempt](const Addresses& stun) { prepare(attempt, stun); });
    }
}

// The first address of each family. Gives up after a second
void TunnelPath::resolve(std::function<void(const Addresses&)> done)
{
    const auto server = stunServer().match(m_Config.stun);
    const quint16 port = server.captured(2).toUShort();
    auto timeout = new QTimer(this);
    timeout->setSingleShot(true);
    timeout->start(RESOLVE_TIMEOUT_MS);
    const int lookup = QHostInfo::lookupHost(server.captured(1), timeout, [timeout, port, done](const QHostInfo& info) {
        if (!timeout->isActive()) {
            return;
        }
        timeout->stop();
        timeout->deleteLater();
        const auto found = info.addresses();
        Addresses addresses;
        for (const auto family : { QAbstractSocket::IPv4Protocol, QAbstractSocket::IPv6Protocol }) {
            const auto address = std::find_if(found.begin(), found.end(), [family](const QHostAddress& each) { return each.protocol() == family; });
            // Whoever answers for the name could send us to the local network
            if (address != found.end() && tunnel::usable({ address->toString().toStdString(), port }, false)) {
                addresses.push_back({ address->toString().toStdString(), port });
            }
        }
        done(addresses);
    });
    connect(timeout, &QTimer::timeout, this, [timeout, lookup, done]() {
        QHostInfo::abortHostLookup(lookup);
        timeout->deleteLater();
        done({});
    });
}

void TunnelPath::prepare(const std::shared_ptr<Attempt>& attempt, const Addresses& stun)
{
    if (!isCurrent(attempt)) {
        return;
    }
    tunnel::Config config;
    config.stun = stun;
    config.test = isTest();
    config.changed = [this, weak = std::weak_ptr<Attempt>(attempt)](tunnel::State state, tunnel::End end) {
        QMetaObject::invokeMethod(this, [this, weak, state, end]() {
            if (const auto attempt = weak.lock()) {
                changed(attempt, state, end);
            }
        }, Qt::QueuedConnection);
    };
    m_Pool.start([this, attempt, config]() {
        const std::shared_ptr<tunnel::Tunnel> tunnel = tunnel::Tunnel::create(config);
        const Addresses candidates = tunnel ? tunnel->candidates() : Addresses();
        QMetaObject::invokeMethod(this, [this, attempt, tunnel, candidates]() {
            if (!isCurrent(attempt)) {
                release(tunnel);
                return;
            }
            attempt->tunnel = tunnel;
            if (candidates.empty()) {
                fail(attempt, tunnel ? tunnel::End::no_path : tunnel::End::error);
                return;
            }
            ask(attempt, candidates);
        }, Qt::QueuedConnection);
    });
}

void TunnelPath::ask(const std::shared_ptr<Attempt>& attempt, const Addresses& candidates)
{
    QJsonArray addresses;
    for (const tunnel::Address& candidate : candidates) {
        addresses.append(QJsonObject { { "ip", QString::fromStdString(candidate.ip) }, { "port", candidate.port } });
    }
    static const char* const NAMES[tunnel::SERVICES] { "http", "https", "rtsp", "video", "control", "audio" };
    const tunnel::Ports local = attempt->tunnel->ports();
    QJsonObject ports;
    for (size_t i = 0; i < local.size(); i++) {
        ports[QLatin1String(NAMES[i])] = local[i];
    }
    const QJsonObject offer { { "key", hex(publicOf(KeyType::Agree, attempt->key)) }, { "candidates", addresses }, { "ports", ports } };
    m_Mailbox->ask(attempt->device, attempt->host, { { "type", "ring" }, { "list_version", attempt->listVersion }, { "tunnel", offer } }, m_Config.now(),
                  [this, attempt](const QJsonObject& answer) { take(attempt, answer); });
}

void TunnelPath::take(const std::shared_ptr<Attempt>& attempt, const QJsonObject& answer)
{
    const auto theirs = answer["code"] == "ring_ok" ? readTunnel(answer["tunnel"]) : std::nullopt;
    if (!theirs) {
        drop(attempt); // asleep, older, turned off or full: none of it is about the networks
        return;
    }
    tunnel::Key send, receive;
    try {
        const TunnelKeys keys = tunnelKeys(attempt->key, theirs->key, publicOf(KeyType::Agree, attempt->key), theirs->key,
                                           publicOf(KeyType::Agree, attempt->device), raw(attempt->host["key"].toString()));
        std::copy(keys.client.cbegin(), keys.client.cend(), send.begin());
        std::copy(keys.host.cbegin(), keys.host.cend(), receive.begin());
    } catch (const Refusal&) {
        drop(attempt); // a key of low order
        return;
    }
    attempt->key = Secret();
    attempt->device = Secret();
    attempt->tunnel->start(send, receive, theirs->candidates);
    OPENSSL_cleanse(send.data(), send.size());
    OPENSSL_cleanse(receive.data(), receive.size());
}

void TunnelPath::changed(const std::shared_ptr<Attempt>& attempt, tunnel::State state, tunnel::End end)
{
    const QString key = attempt->host["key"].toString();
    const bool attempting = isCurrent(attempt);
    if (state == tunnel::State::open && attempting) {
        const tunnel::Ports ports = attempt->tunnel->ports();
        {
            QMutexLocker lock(&s_Lock);
            s_Opened[key] = { attempt->certificate, ports, attempt->tunnel };
        }
        if (const auto before = m_Open.value(key)) {
            release(std::move(before->tunnel));
        }
        m_Attempts.remove(key);
        m_Open[key] = attempt;
        qInfo() << "Direct connection with no open ports";
        if (!m_Config.addHost(attempt->certificate, attempt->host["name"].toString(), { NvAddress(LOCAL_ADDRESS, ports[tunnel::HTTP]) })) {
            changed(attempt, tunnel::State::ended, tunnel::End::closed); // it is known here by another certificate, which stays
        }
    }
    else if (state == tunnel::State::ended && attempting) {
        fail(attempt, end);
    }
    else if (state == tunnel::State::ended && m_Open.value(key) == attempt) {
        qInfo() << "The direct connection with no open ports ended:" << int(end);
        {
            QMutexLocker lock(&s_Lock);
            s_Opened[key].tunnel.reset(); // the attempt still has it
            s_Opened[key].end = end;
        }
        m_Open.remove(key);
        release(std::move(attempt->tunnel));
    }
}

void TunnelPath::drop(const std::shared_ptr<Attempt>& attempt)
{
    m_Attempts.remove(attempt->host["key"].toString());
    release(std::move(attempt->tunnel));
}

void TunnelPath::fail(const std::shared_ptr<Attempt>& attempt, tunnel::End end)
{
    drop(attempt);
    qInfo() << "No direct connection without open ports:" << int(end);
    if (end == tunnel::End::no_path) {
        QMutexLocker lock(&s_Lock);
        s_Refused.insert(attempt->certificate);
    }
    emit failed(attempt->certificate, int(end));
}

// In another thread, as it waits for that of the tunnel
void TunnelPath::release(std::shared_ptr<tunnel::Tunnel> tunnel)
{
    if (tunnel) {
        m_Pool.start([tunnel = std::move(tunnel)]() mutable { tunnel.reset(); });
    }
}

void TunnelPath::giveAddress(NvComputer& computer)
{
    QWriteLocker lock(&computer.lock);
    if (computer.activeAddress.isNull() && computer.localAddress.isNull() && computer.remoteAddress.isNull() && computer.ipv6Address.isNull() &&
            computer.manualAddress.isNull()) {
        // NvComputer needs one. This one is never saved, and nothing answers there, so the account is asked
        computer.activeAddress = NvAddress(LOCAL_ADDRESS, 1);
    }
}

bool TunnelPath::owns(const QString& address, quint16 port)
{
    QMutexLocker lock(&s_Lock);
    return find(address, tunnel::HTTP, port);
}

bool TunnelPath::lost(const QString& address, quint16 port)
{
    QMutexLocker lock(&s_Lock);
    const Local* opened = find(address, tunnel::HTTP, port);
    if (!opened) {
        return false;
    }
    // The main thread, which takes note of an end, does nothing else during a stream
    const tunnel::End end = opened->tunnel ? opened->tunnel->end() : opened->end;
    return end != tunnel::End::none && end != tunnel::End::closed;
}

quint16 TunnelPath::port(const QUrl& host, quint16 audioPort)
{
    QMutexLocker lock(&s_Lock);
    const Local* opened = find(host.host(), tunnel::HTTPS, quint16(host.port(0)));
    return opened ? opened->ports[tunnel::AUDIO] : audioPort;
}

bool TunnelPath::refused(const QSslCertificate& certificate)
{
    QMutexLocker lock(&s_Lock);
    return s_Refused.contains(certificate);
}

QByteArray TunnelPath::openComputers()
{
    QHash<QString, Local> all;
    {
        QMutexLocker lock(&s_Lock);
        all = s_Opened;
    }
    // Also one whose tunnel just ended: that is why a lost stream opens again
    QByteArrayList computers;
    for (const Local& opened : std::as_const(all)) {
        if (s_Instance && s_Instance->m_Config.isAt(opened.certificate, NvAddress(LOCAL_ADDRESS, opened.ports[tunnel::HTTP]))) {
            computers.append(hex(sha256(opened.certificate.toDer())).toLatin1());
        }
    }
    return computers.join(',');
}
