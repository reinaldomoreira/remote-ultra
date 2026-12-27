#include "account.h"
#include "internet.h"
#include "launcher.h"
#include "recoverysheet.h"
#include "settingsfile.h"

#include <QElapsedTimer>
#include <QDateTime>
#include <QDir>
#include <QSettings>

#include <algorithm>

using namespace AccountFormat;

#define REFRESH_SECONDS 60
#define JOIN_INTERVAL_MS 2000
#define LIMITED_INTERVAL_MS 10000
#define JOINING_SECONDS 5 // between two rings to a host that just joined
#define JOIN_MISSES 3 // the other side may be connecting again

static QByteArray der(const QJsonObject& device)
{
    return QByteArray::fromBase64(device["certificate"].toString().toLatin1());
}

static int versionOf(const QJsonObject& list)
{
    return list["version"].toInt();
}

static QJsonObject withCertificate(const QJsonObject& list, const QJsonValue& certificate)
{
    for (const QJsonObject& device : devicesOf(list)) {
        if (device["certificate"] == certificate) {
            return device;
        }
    }
    return {};
}

static void sealFor(QJsonObject& device, const Secret& seed)
{
    const QByteArray key = raw(device["key"].toString());
    if (device["kind"] == "client") {
        device["seed"] = hex(sealSecret("seed", seed, key));
    }
    else if (device["kind"] == "host") {
        device["recovery"] = hex(sealSecret("host-recovery", recoveryKey(seed), key));
    }
}

static void sealForAll(QJsonObject& list, const Secret& seed)
{
    QJsonArray devices;
    for (QJsonObject device : devicesOf(list)) {
        sealFor(device, seed);
        devices.append(device);
    }
    list["devices"] = devices;
    list["recovery_check"] = recoveryCheck(recoveryKey(seed));
}

static void append(QJsonObject& list, const char* field, const QJsonObject& entry, int max)
{
    QJsonArray entries = list[QLatin1String(field)].toArray();
    entries.append(entry);
    while (entries.size() > max) {
        entries.removeFirst();
    }
    list[QLatin1String(field)] = entries;
}

// Takes the devices out that match, and remembers them as removed
static void removeDevices(QJsonObject& list, const std::function<bool(const QJsonObject&)>& leaves)
{
    QJsonArray devices;
    for (const QJsonObject& device : devicesOf(list)) {
        if (!leaves(device)) {
            devices.append(device);
        }
        else if (!device["certificate"].toString().isEmpty()) { // one of an unknown kind may have none
            append(list, "removed", { { "key", device["key"] }, { "certificate", fingerprint(device["certificate"].toString()) } }, MAX_REMOVED);
        }
    }
    list["devices"] = devices;
}

// The computers that a new list no longer has are told, as long as it takes. dismissed: without a notice
static void trackLeaving(QJsonArray& leaving, const QByteArray& before, const QJsonObject& after, bool dismissed)
{
    for (QJsonObject host : before.isEmpty() ? QList<QJsonObject>() : devicesOf(readList(before), "host")) {
        if (deviceOf(after, host["key"].toString()).isEmpty() &&
                std::none_of(leaving.begin(), leaving.end(), [&](const QJsonValue& entry) { return entry["key"] == host["key"]; })) {
            if (dismissed) {
                host["dismissed"] = true;
            }
            leaving.append(host);
        }
    }
    for (int i = leaving.size() - 1; i >= 0; i--) { // some are back with a new key
        if (!withCertificate(after, leaving.at(i)["certificate"]).isEmpty() || leaving.size() - i > MAX_DEVICES) {
            leaving.removeAt(i);
        }
    }
}

// The same computer joins again with a new key: its old entry goes
static QString addDevice(QJsonObject& list, QJsonObject device, const Secret& seed)
{
    removeDevices(list, [&](const QJsonObject& old) { return old["certificate"] == device["certificate"]; });
    QJsonArray devices = list["devices"].toArray();
    if (devices.size() >= MAX_DEVICES) {
        return "full";
    }
    sealFor(device, seed);
    devices.append(device);
    list["devices"] = devices;
    return {};
}

Account::Account(const Config& config, QObject* parent)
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
          complete.name = fitName(complete.name);
          return complete;
      }()),
      m_Mailbox(config.mailbox)
{
    m_Pool.setMaxThreadCount(1);
    m_Tick.setInterval(1000);
    connect(&m_Tick, &QTimer::timeout, this, &Account::tick);
    m_Retry.setInterval(1000);
    connect(&m_Retry, &QTimer::timeout, this, &Account::retry);
    if (available()) {
        load();
    }
}

Account::~Account()
{
    m_Pool.waitForDone();
}

bool Account::available() const
{
    // The windows of this app that only stream leave it to the one that opened them
    return !m_Config.mailbox.isEmpty() && !Launcher::isLaunchedProcess();
}

QString Account::state() const
{
    return m_Damaged ? "damaged" : m_State.list.isEmpty() ? "none" : m_State.seed.isEmpty() ? "rejoin" : !m_DoubtedBy.isEmpty() ? "maybe_removed" : "member";
}

// Why the list can't be changed now
QString Account::obstacle() const
{
    const QString now = state();
    return now != "member" ? now : trustedOther().isEmpty() ? QString() : "merge_first";
}

QJsonObject Account::list() const
{
    return readList(m_State.list);
}

QString Account::key() const
{
    return list()["key"].toString();
}

QJsonObject Account::ownEntryIn(const QJsonObject& list) const
{
    return deviceOf(list, hex(publicOf(KeyType::Agree, m_State.device)));
}

QJsonObject Account::selfAs(const Secret& device) const
{
    return { { "kind", "client" }, { "name", m_Config.name }, { "certificate", QString::fromLatin1(m_Config.certificate.toBase64()) },
             { "key", hex(publicOf(KeyType::Agree, device)) } };
}

QVariantList Account::devices() const
{
    QVariantList devices;
    if (m_State.list.isEmpty()) {
        return devices;
    }
    const QJsonObject mine = list();
    const QString self = hex(publicOf(KeyType::Agree, m_State.device));
    for (const QJsonObject& device : devicesOf(mine)) {
        const QString key = device["key"].toString();
        devices.append(QVariantMap {
            { "key", key },
            { "kind", device["kind"].toString() },
            { "name", device["name"].toString() },
            { "self", key == self },
            { "confirmed", device["kind"] != "host" || (m_State.confirmed.value(key) == versionOf(mine) && !m_Others.contains(key)) },
            { "code", m_Codes.value(key) },
            { "otherCertificate", m_OtherCertificate.contains(key) },
        });
    }
    return devices;
}

QVariantList Account::unconfirmed() const
{
    QVariantList hosts;
    if (m_State.list.isEmpty()) {
        return hosts;
    }
    const QJsonObject mine = list();
    const auto add = [&](const QJsonObject& host, bool removed) {
        const QString key = host["key"].toString();
        hosts.append(QVariantMap { { "key", key }, { "name", host["name"].toString() }, { "removed", removed },
                                    { "code", conflicts(key) ? "conflict" : m_Others.contains(key) ? "unknown_key" : m_Codes.value(key) } }); // whatever it said
    };
    for (const QJsonObject& host : devicesOf(mine, "host")) {
        const QString key = host["key"].toString();
        if (m_State.confirmed.value(key) != versionOf(mine) || m_Others.contains(key)) {
            add(host, false);
        }
    }
    for (const QJsonValue& host : m_State.leaving) {
        if (!host["dismissed"].toBool()) {
            add(host.toObject(), true);
        }
    }
    return hosts;
}

bool Account::hiddenUnconfirmed() const
{
    return std::any_of(m_State.leaving.begin(), m_State.leaving.end(), [&](const QJsonValue& host) {
        return host["dismissed"].toBool() && m_Codes.value(host["key"].toString()) != "unknown_sender";
    });
}

bool Account::conflicts(const QString& host) const
{
    const auto other = m_Others.constFind(host);
    return other != m_Others.constEnd() && (other->trusted || other->related || !deviceOf(list(), host).isEmpty());
}

QStringList Account::conflictWith() const
{
    QStringList names;
    for (auto it = m_Others.begin(); it != m_Others.end(); ++it) {
        if (conflicts(it.key())) {
            names.append(it->name);
        }
    }
    return names;
}

QString Account::doubtedBy() const
{
    return m_DoubtedBy.isEmpty() ? QString() : deviceOf(list(), m_DoubtedBy)["name"].toString();
}

QString Account::unsavedCode() const
{
    return m_State.sheetUnsaved && !m_State.seed.isEmpty() ? recoveryCode(m_State.seed) : QString();
}

// Whoever calls it later checks that the account is still the same one
template<typename Function> auto Account::guarded(Function function)
{
    return [this, generation = m_Generation, function = std::move(function)](const auto&... arguments) {
        if (generation == m_Generation) {
            function(arguments...);
        }
    };
}

template<typename Work, typename Then> void Account::inBackground(Work work, Then then)
{
    m_Pool.start([this, work = std::move(work), then = guarded(std::move(then))]() {
        auto result = work();
        QMetaObject::invokeMethod(this, [then, result = std::move(result)]() { then(result); }, Qt::QueuedConnection);
    });
}

bool Account::begin(bool member, bool contacts)
{
    const QString refusal = !available() ? "unavailable" : m_Busy ? "busy" : m_Typing ? "joining" : contacts && !Internet::allowed() ? "internet_off" : QString();
    if (!refusal.isEmpty()) {
        emit finished(refusal);
        return false;
    }
    load(); // another window of this app may have changed it
    if (m_Damaged || member == m_State.list.isEmpty()) {
        emit finished(m_Damaged ? "damaged" : member ? "no_account" : "has_account");
        return false;
    }
    m_Busy = true;
    emit changed();
    return m_Busy; // whoever heard of it may have left
}

void Account::finish(const QString& code)
{
    m_Busy = false;
    emit finished(code);
    emit changed();
}

void Account::load()
{
    State state;
    const Secret saved = QSettings().value(m_Config.setting).toByteArray();
    m_Saved = saved;
    m_Damaged = false;
    try {
        if (!saved.isEmpty()) {
            const QJsonObject from = parse(saved);
            state.notices = from["notices"].toArray();
            if (from.keys() != QStringList("notices")) { // those alone are of an account that is gone
                state.device = raw(from["device"].toString());
                state.seed = raw(from["seed"].toString());
                const auto list = readSigned(from);
                if (!list || deviceOf(readList(list->list), hex(publicOf(KeyType::Agree, state.device))).isEmpty()) {
                    throw Refusal { "malformed" };
                }
                state.list = list->list;
                state.signature = list->signature;
                const QJsonObject confirmed = from["confirmed"].toObject();
                for (auto it = confirmed.begin(); it != confirmed.end(); ++it) {
                    state.confirmed[it.key()] = it.value().toInt();
                }
                state.leaving = from["leaving"].toArray();
                state.merged = from["merged"].toVariant().toStringList();
                state.sheetUnsaved = from["sheet_unsaved"].toBool();
            }
        }
    } catch (const Refusal& refusal) {
        qWarning() << "The saved account is not usable:" << refusal.code;
        state = State();
        m_Damaged = true;
    }
    if (!m_State.list.isEmpty() && state.device != m_State.device && m_Config.closeTunnels) { // another window left the account
        m_Config.closeTunnels();
    }
    if (state.list != m_State.list) {
        m_Generation++;
        m_Others.clear();
        m_Sent.clear();
        m_Floor = 0;
        m_DoubtedBy.clear();
    }
    m_State = state;
}

bool Account::save(const State& state)
{
    QJsonObject confirmed;
    for (auto it = state.confirmed.begin(); it != state.confirmed.end(); ++it) {
        confirmed[it.key()] = it.value();
    }
    // shortcut: two windows that write in the same instant can still undo each other, take a HostLock if that ever happens.
    // One value, so that a crash can't leave half of a change
    const Secret bytes = state.list.isEmpty() ? state.notices.isEmpty() ? QByteArray() : write({ { "notices", state.notices } })
                       : write({ { "device", hex(state.device) }, { "seed", hex(state.seed) }, { "list", QString::fromLatin1(state.list.toBase64()) },
                                 { "signature", hex(state.signature) }, { "confirmed", confirmed }, { "leaving", state.leaving }, { "merged", QJsonArray::fromStringList(state.merged) },
                                 { "sheet_unsaved", state.sheetUnsaved }, { "notices", state.notices } });
    QSettings settings;
    settings.sync();
    if (settings.value(m_Config.setting).toByteArray() != m_Saved) {
        return false; // another window of this app changed it, and this one would undo that
    }
    SettingsFile::limitToOwner(settings);
    bytes.isEmpty() ? settings.remove(m_Config.setting) : settings.setValue(m_Config.setting, bytes);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        qWarning() << "Unable to save the account";
        // Otherwise Qt would go on giving the value that was not saved
        m_Saved.isEmpty() ? settings.remove(m_Config.setting) : settings.setValue(m_Config.setting, m_Saved);
        return false;
    }
    m_Saved = bytes;
    return true;
}

// code: how what is still running ends
void Account::erase(const QString& code)
{
    m_Generation++;
    if (m_Config.closeTunnels) {
        m_Config.closeTunnels();
    }
    QSettings settings;
    settings.sync();
    const Secret saved = settings.value(m_Config.setting).toByteArray();
    bool ours = saved == m_Saved;
    try {
        ours = ours || parse(saved)["device"] == hex(m_State.device); // another window of this app changed it
    } catch (const Refusal&) {
    }
    if (ours) { // and not an account that another window has joined since
        settings.remove(m_Config.setting);
        settings.sync();
    }
    m_State = State();
    m_Saved = Secret();
    if (code == "removed") {
        m_State.notices.append(QJsonObject { { "what", code } }); // there may be no window to tell it now
        save(m_State); // which refuses if another window has saved something since
    }
    m_Damaged = false;
    m_Pending = {};
    m_Codes.clear();
    m_Sent.clear();
    m_Rung.clear();
    m_Turns = Turns();
    m_Located.clear();
    m_OtherCertificate.clear();
    m_UpToDate.clear();
    m_DoubtedBy.clear();
    m_Floor = 0;
    m_RefreshedAt.reset();
    m_Others.clear();
    m_Answers.clear();
    m_Answered.clear();
    m_Join.clear();
    m_Showing.reset();
    m_Typing.reset();
    m_Joining.clear();
    m_Tick.stop();
    if (m_Busy) {
        finish(code);
    }
}

Secret Account::newWords() const
{
    return drawWords(m_Config.portuguese && m_Config.portuguese());
}

Account::Watch Account::startWatch() const
{
    return { m_Config.steady(), m_Config.now() };
}

// The steady clock may stand still while the computer sleeps; the other one can be set, which here only ends things early
qint64 Account::elapsed(const Watch& since) const
{
    return qMax(m_Config.steady() - since.steady, m_Config.now() - since.wall);
}

// Asks a host at its own address. done always gets a code: that of the host, or why there is none
void Account::ask(const QJsonObject& host, const QJsonObject& request, std::function<void(const QJsonObject&)> done)
{
    m_Mailbox.ask(m_State.device, host, request, m_Config.now(), guarded(std::move(done)));
}

void Account::refresh()
{
    if (!available() || m_State.list.isEmpty() || (m_RefreshedAt && m_Config.steady() - *m_RefreshedAt < REFRESH_SECONDS)) {
        return;
    }
    m_RefreshedAt = m_Config.steady();
    if (!m_Busy) {
        load(); // another window of this app may have changed it
        emit changed();
        if (m_State.list.isEmpty()) {
            return;
        }
    }
    m_Sent.clear();
    m_UpToDate.clear();
    for (const QJsonObject& host : devicesOf(list(), "host")) {
        ring(host);
    }
    for (const QJsonValue& host : m_State.leaving) {
        sendList(host.toObject());
    }
}

void Account::hostUnreachable(const QSslCertificate& certificate)
{
    if (!available() || m_State.list.isEmpty()) {
        return;
    }
    const QJsonObject host = withCertificate(list(), QString::fromLatin1(certificate.toDer().toBase64()));
    if (host["kind"] != "host") {
        return;
    }
    if (m_Turns.mayStart(host["key"].toString(), m_Config.steady())) {
        ring(host);
    }
    m_Turns.want(host["key"].toString()); // once more after the minute, if it is still away
    m_Retry.start();
}

void Account::retry()
{
    if (m_State.list.isEmpty() || !Internet::allowed()) {
        m_Turns.wantNone();
    }
    const QStringList due = m_Turns.take(m_Config.steady());
    for (const QString& key : due) {
        const QJsonObject host = deviceOf(list(), key);
        if (host["kind"] == "host" && m_Config.isOffline && m_Config.isOffline(QSslCertificate(der(host), QSsl::Der))) {
            ring(host);
        }
    }
    if (!m_Turns.isWaiting()) {
        m_Retry.stop();
    }
}

void Account::ring(const QJsonObject& host)
{
    const QString key = host["key"].toString();
    m_Rung[key] = m_Config.steady();
    m_Turns.started(key, m_Config.steady());
    ask(host, { { "type", "ring" }, { "list_version", versionOf(list()) } }, [this, host, key](const QJsonObject& answer) {
        heard(key, answer["code"].toString());
        if (answer["unreached"].toBool()) {
            m_Turns.missed(key, m_Config.steady());
            m_Retry.start();
        }
        else {
            m_Turns.reached(key);
        }
        const QJsonObject mine = list();
        if (deviceOf(mine, key)["kind"] != "host") {
            return; // it left meanwhile
        }
        if (answer["code"] == "unknown_sender") {
            notKnownBy(key);
            sendList(host); // it may not know this device yet
        }
        else if (answer["code"] == "ring_ok") {
            m_Located.insert(key);
            m_Joining.remove(key);
            if (m_Join["state"] == "approved" && m_Showing && m_Showing->device["key"] == key) {
                m_Join.remove("adding");
            }
            QList<NvAddress> addresses;
            for (const Address& address : usableAddresses(answer["addresses"])) {
                addresses.append(NvAddress(address.ip, address.port));
            }
            if (isCertificate(host["certificate"].toString())) {
                const QSslCertificate certificate(der(host), QSsl::Der);
                const auto tried = [certificate, openTunnel = m_Config.openTunnel](bool answered) {
                    if (!answered && openTunnel) {
                        openTunnel(certificate);
                    }
                };
                if (addresses.isEmpty()) {
                    tried(false);
                }
                else if (m_Config.addHost && m_Config.addHost(certificate, host["name"].toString(), addresses, tried)) {
                    m_OtherCertificate.remove(key);
                }
                else {
                    m_OtherCertificate.insert(key);
                }
            }

            const qint64 version = answer["list_version"].toInteger();
            if (version != versionOf(mine) && m_State.confirmed.value(key) == versionOf(mine)) {
                unconfirm(key);
                m_Sent.remove(key); // it may have confirmed after it gave this answer, and does so again
            }
            if (version > versionOf(mine)) {
                ask(host, { { "type", "list" } }, [this, host](const QJsonObject& answer) { takeAnswer(host, answer); });
            }
            else if (version < versionOf(mine) || m_State.confirmed.value(key) != versionOf(mine)) {
                sendList(host);
            }
            else {
                confirm(key, versionOf(mine));
            }
        }
        emit changed();
    });
}

// Once for each version until the next refresh, whatever the host answers
void Account::sendList(const QJsonObject& host)
{
    const QString key = host["key"].toString();
    const int version = versionOf(list());
    if (m_Sent.value(key) == version) {
        return;
    }
    m_Sent[key] = version;
    const bool leaves = deviceOf(list(), key).isEmpty();
    ask(host, { { "type", "list" }, { "list", QString::fromLatin1(m_State.list.toBase64()) }, { "signature", hex(m_State.signature) } },
        [this, host, key, version, leaves](QJsonObject answer) {
            if (!answer.contains("reply_to")) {
                m_Sent.remove(key); // it never got there
            }
            else if (answer["code"] == "accepted" || answer["code"] == "same") {
                confirm(key, version, leaves);
                if (leaves) {
                    // It is not asked again, so one that it made up would stay
                    answer.remove("list");
                    m_Others.remove(key);
                }
                if (!m_Located.contains(key) && !deviceOf(list(), key).isEmpty()) {
                    ring(host);
                }
            }
            takeAnswer(host, answer);
        });
}

void Account::sendToAll()
{
    for (const QJsonObject& host : devicesOf(list(), "host")) {
        sendList(host);
    }
    for (const QJsonValue& host : m_State.leaving) {
        sendList(host.toObject());
    }
}

// leaves: that list has removed the host
void Account::confirm(const QString& host, int version, bool leaves)
{
    if (!leaves && version == versionOf(list())) {
        m_UpToDate.insert(host);
        m_DoubtedBy.clear();
    }
    State next = m_State;
    next.confirmed[host] = qMax(next.confirmed.value(host), version);
    for (int i = next.leaving.size() - 1; i >= 0; i--) {
        if (leaves && next.leaving.at(i)["key"] == host) {
            next.leaving.removeAt(i);
        }
    }
    if ((next.confirmed != m_State.confirmed || next.leaving != m_State.leaving) && save(next)) {
        m_State = next;
    }
}

// A computer that had this device in its list has it no more. It doesn't say why, and a bad one could make it up, so this
// erases nothing. Another computer that answered with our list knows better
void Account::notKnownBy(const QString& host)
{
    if (m_State.confirmed.contains(host) && m_UpToDate.isEmpty() && deviceOf(list(), host)["kind"] == "host") {
        m_DoubtedBy = host;
    }
}

void Account::heard(const QString& host, const QString& code)
{
    static const QStringList REFUSALS { "newer_format", "version_limit", "unknown_sender" };
    m_Codes[host] = code;
    if (REFUSALS.contains(code)) {
        unconfirm(host);
    }
}

// What it confirmed before is not so any more. It stays known as one that had this device, see notKnownBy()
void Account::unconfirm(const QString& host)
{
    if (m_State.confirmed.value(host) != 0) {
        m_State.confirmed[host] = 0;
        save(m_State);
    }
}

void Account::takeAnswer(const QJsonObject& host, const QJsonObject& answer)
{
    heard(host["key"].toString(), answer["code"].toString());
    if (answer["code"] == "unknown_sender") {
        notKnownBy(host["key"].toString());
    }
    if (const auto theirs = readSigned(answer)) {
        consider(host, *theirs);
    }
    emit changed();
}

// The list that a host has. Any host can send one that it made up, or an old one
void Account::consider(const QJsonObject& host, const Signed& theirs)
{
    const QString from = host["key"].toString();
    const QJsonObject mine = list();
    QJsonObject read;
    QString code;
    const Other known = m_Others.take(from);
    try {
        code = judgeList(key(), m_State.list, theirs.list, theirs.signature);
        read = readList(theirs.list);
    } catch (const Refusal& refusal) {
        code = refusal.code;
    }
    if (code == "same") {
        confirm(from, versionOf(mine));
        return;
    }
    if (read.isEmpty() || code == "bad_signature") {
        heard(from, code);
        return;
    }

    if (versionOf(read) == MAX_VERSION) {
        heard(from, "version_limit"); // no list can follow it
        return;
    }
    if (versionOf(read) - versionOf(mine) > MAX_VERSION_STEP) {
        heard(from, "version_limit");
        return;
    }
    if (code == "accepted") {
        // Two edits at once can leave one with a higher version that never had a device of ours: nobody removed it, so
        // this is a merge too. An entry that no longer fits in `removed` can't be told from that
        const QJsonArray gone = read["removed"].toArray();
        const auto ours = devicesOf(mine);
        const bool follows = gone.size() == MAX_REMOVED || ownEntryIn(read).isEmpty() || std::all_of(ours.begin(), ours.end(), [&](const QJsonObject& device) {
            return !deviceOf(read, device["key"].toString()).isEmpty() ||
                    std::any_of(gone.begin(), gone.end(), [&](const QJsonValue& entry) { return entry["key"] == device["key"]; });
        });
        if (follows) {
            takeOver(theirs);
            if (!m_State.list.isEmpty()) {
                confirm(from, versionOf(read));
            }
            return;
        }
    }
    else if (mergeAsks(mine, read).nothing || m_State.merged.contains(hex(sha256(theirs.list)))) {
        unconfirm(from); // if it said before that it has ours
        sendList(host);
        return;
    }

    if (leadsTo(mine["links"].toArray(), read["key"].toString(), key())) {
        m_Floor = qMax(m_Floor, qint64(versionOf(read)));
    }
    const QJsonArray links = mine["links"].toArray();
    const bool related = std::any_of(links.begin(), links.end(), [&](const QJsonValue& link) {
        const QString before = link["from"].toString();
        return leadsTo(links, before, key()) && leadsTo(read["links"].toArray(), before, read["key"].toString());
    });
    m_Others[from] = { theirs, code != "unknown_key" || (known.trusted && known.list.list == theirs.list), host["name"].toString(), related };
}

void Account::takeOver(const Signed& theirs)
{
    const QJsonObject before = list();
    const QJsonObject after = readList(theirs.list);
    const QJsonObject own = ownEntryIn(after);
    if (own["kind"] != "client") {
        erase("removed");
        emit removed();
        emit changed();
        return;
    }

    State next = m_State;
    next.list = theirs.list;
    next.signature = theirs.signature;
    try {
        next.seed = openSecret("seed", next.device, raw(own["seed"].toString()));
        if (recoveryCheck(recoveryKey(next.seed)) != after["recovery_check"].toString()) {
            next.seed = Secret();
        }
    } catch (const Refusal&) {
        next.seed = Secret();
    }
    // The device that replaced the seed has shown the sheet of the new one
    next.sheetUnsaved = next.sheetUnsaved && next.seed == m_State.seed;
    // The device that removed them shows the notice: one that already knows it never answers again
    trackLeaving(next.leaving, m_State.list, after, true);
    QList<QJsonObject> added = devicesOf(after);
    added.removeIf([&](const QJsonObject& device) {
        const QJsonObject old = deviceOf(before, device["key"].toString()); // with another certificate it is another device
        return !old.isEmpty() && old["kind"] == device["kind"] && old["certificate"] == device["certificate"];
    });
    for (const QJsonObject& device : added) {
        if (next.notices.size() < MAX_DEVICES) { // more would only keep the person from the page where they can act
            next.notices.append(QJsonObject { { "what", "added" }, { "name", fitName(device["name"].toString()) }, { "kind", device["kind"] } });
        }
    }
    if (!save(next)) {
        return;
    }
    m_State = next;
    m_UpToDate.clear();
    m_DoubtedBy.clear();

    // What the others have means something else now
    const auto others = std::exchange(m_Others, {});
    for (auto it = others.begin(); it != others.end() && !m_State.list.isEmpty(); ++it) {
        const QJsonObject host = deviceOf(list(), it.key());
        if (!host.isEmpty()) {
            consider(host, it->list);
        }
    }

    // Last, as whoever hears of it may leave the account
    for (const QJsonObject& device : added) {
        if (device["kind"] == "host" && !m_State.list.isEmpty()) {
            ring(device);
        }
    }
    if (m_Showing && !m_Showing->session.over && !m_Showing->session.approvedAt && after["key"] != before["key"]) {
        endShowing("account_changed");
    }
}

// The newest list, from every host that is online
void Account::gather(std::function<void()> done, int round)
{
    if (round == 0) {
        m_UpToDate.clear();
        m_Unreached = false;
    }
    const auto hosts = devicesOf(list(), "host");
    if (hosts.isEmpty()) {
        done();
        return;
    }
    const auto left = std::make_shared<int>(int(hosts.size()));
    m_Unreached = round == 0;
    const QByteArray before = m_State.list;
    for (const QJsonObject& host : hosts) {
        ask(host, { { "type", "list" } }, [=](const QJsonObject& answer) {
            const int generation = m_Generation;
            m_Unreached = m_Unreached && !answer.contains("reply_to");
            takeAnswer(host, answer);
            if (generation != m_Generation || --*left > 0) {
                return;
            }
            if (m_State.list != before && round < 2) {
                gather(done, round + 1); // it may name other hosts
            }
            else {
                done();
            }
        });
    }
}

QString Account::trustedOther() const
{
    const auto other = std::find_if(m_Others.begin(), m_Others.end(), [](const Other& other) { return other.trusted; });
    return other == m_Others.end() ? QString() : other.key();
}

// theirWords: those that made the lists of the others
void Account::makeKeys(const Secret& words, const Secret& theirWords, const Secret& nextWords, const Secret& nextSeed, std::function<void(const Keys&)> then)
{
    Keys given;
    given.words = words;
    given.theirWords = theirWords;
    given.nextWords = nextWords;
    given.nextSeed = nextSeed;
    given.before = m_State.list;
    inBackground([given, state = m_State, others = m_Others, key = key()]() {
        Keys keys = given;
        try {
            keys.mine = accountKey(keys.words, state.seed);
            if (hex(publicOf(KeyType::Sign, keys.mine)) != key) {
                keys.error = "wrong_words";
                return keys;
            }
            for (auto it = others.begin(); it != others.end() && keys.host.isEmpty(); ++it) {
                keys.theirs = mergeKey(key, keys.mine, state.device, keys.theirWords, it->list);
                if (!keys.theirs.isEmpty()) {
                    keys.host = it.key();
                    keys.theirList = it->list.list;
                }
            }
            keys.next = keys.nextSeed == state.seed ? keys.mine : accountKey(keys.nextWords, keys.nextSeed);
        } catch (const Refusal& refusal) {
            keys.error = refusal.code;
        }
        return keys;
    }, [this, then](const Keys& keys) {
        if (m_Others.contains(keys.host) && m_Others[keys.host].list.list == keys.theirList) {
            m_Others[keys.host].trusted = true;
        }
        const QString error = !keys.error.isEmpty() ? keys.error : m_State.list != keys.before ? "list_changed" : QString();
        error.isEmpty() ? then(keys) : finish(error);
    });
}

// Changes the list. The words are checked by the key they give
void Account::edit(const QString& typed, KeyChange keyChange, bool gathered, Change change, std::function<void()> done)
{
    Secret words;
    try {
        words = normalizeWords(typed);
    } catch (const Refusal& refusal) {
        finish(refusal.code);
        return;
    }

    const auto make = [=]() {
        if (!obstacle().isEmpty()) {
            finish(obstacle());
            return;
        }
        const Secret nextWords = keyChange == KeyChange::NewWords ? newWords() : words;
        const Secret nextSeed = keyChange == KeyChange::None ? m_State.seed : Secret(randomBytes(16));
        const auto conclude = [=](const Keys& keys) { apply(keys, keyChange, change, done); };
        makeKeys(words, words, nextWords, nextSeed, [=](const Keys& keys) {
            if (keyChange != KeyChange::NewWords || !trustedOther().isEmpty()) {
                conclude(keys); // which refuses to edit if there is something to merge
                return;
            }
            // Makes the keys again, so that they don't wait in memory
            m_Pending = [=]() { makeKeys(words, words, nextWords, nextSeed, conclude); };
            emit sheetMade(QString::fromLatin1(nextWords), recoveryCode(nextSeed));
        });
    };
    if (gathered) {
        make();
    }
    else {
        gather(make);
    }
}

void Account::apply(const Keys& keys, KeyChange keyChange, const Change& change, const std::function<void()>& done)
{
    QString error = !trustedOther().isEmpty() ? "merge_first" : m_State.list != keys.before ? "list_changed" : obstacle();
    QJsonObject list = this->list();
    if (error.isEmpty()) {
        error = change(list);
    }
    if (!error.isEmpty()) {
        finish(error);
        return;
    }

    State next = m_State;
    try {
        list["version"] = qMax(list["version"].toInteger(), m_Floor) + 1;
        if (keyChange != KeyChange::None) {
            append(list, "links", signLink(keys.mine, publicOf(KeyType::Sign, keys.next)), MAX_LINKS);
            sealForAll(list, keys.nextSeed);
            next.seed = keys.nextSeed;
            next.sheetUnsaved = keyChange == KeyChange::NewSeed; // confirmWords() was for the whole sheet
        }
        error = commit(next, list, keys.next);
    } catch (const Refusal& refusal) {
        error = refusal.code;
    }
    if (error.isEmpty()) {
        done();
        if (keyChange == KeyChange::NewSeed) {
            emit sheetMade(QString(), recoveryCode(keys.nextSeed));
        }
    }
    finish(error);
}

void Account::confirmWords(bool kept)
{
    if (const auto pending = std::exchange(m_Pending, {})) {
        kept ? pending() : finish("cancelled");
    }
}

void Account::confirmSheet()
{
    if (m_Busy) {
        return; // the sheet of confirmWords(), which is not in use yet
    }
    load(); // another window of this app may have changed it
    if (m_State.sheetUnsaved) {
        State next = m_State;
        next.sheetUnsaved = false;
        if (save(next)) {
            m_State = next;
        }
    }
    emit changed();
}

void Account::noticed(const QVariantMap& notice)
{
    if (!m_Busy) {
        load(); // another window of this app may have changed it
    }
    for (int i = 0; i < m_State.notices.size(); i++) {
        if (m_State.notices.at(i).toObject().toVariantMap() == notice) {
            m_State.notices.removeAt(i);
            save(m_State); // if that fails it comes back later, but not at once
            break;
        }
    }
    emit changed();
}

QUrl Account::sheetFile() const
{
    return QUrl::fromLocalFile(RecoverySheet::newFile(m_Config.sheets, QDateTime::fromSecsSinceEpoch(m_Config.now()).date()));
}

QString Account::saveSheet(const QUrl& file, const QString& text) const
{
    return RecoverySheet::save(file.toLocalFile(), text) ? QDir::toNativeSeparators(file.toLocalFile()) : QString();
}

void Account::dismiss(const QString& key)
{
    State next = m_State;
    for (int i = 0; i < next.leaving.size(); i++) {
        if (next.leaving.at(i)["key"] == key) {
            QJsonObject host = next.leaving.at(i).toObject();
            host["dismissed"] = true;
            next.leaving.replace(i, host);
        }
    }
    if (next.leaving != m_State.leaving && save(next)) {
        m_State = next;
        emit changed();
    }
}

// Signs, saves and sends a list. next: what is saved with it, still with the list that this one follows, if any
QString Account::commit(State next, const QJsonObject& list, const Secret& key, const Signed& alsoAfter)
{
    if (list["version"].toInteger() > MAX_VERSION) {
        return "version_limit";
    }
    if (deviceOf(list, hex(publicOf(KeyType::Agree, next.device)))["kind"] != "client") {
        return "this_device"; // it would be out
    }
    try {
        // As the others will judge it
        const Signed made = signList(list, key);
        for (const QByteArray& before : { next.list, alsoAfter.list }) {
            if (!before.isEmpty() && judgeList(readList(before)["key"].toString(), before, made.list, made.signature) != "accepted") {
                return "refused";
            }
        }

        for (const QByteArray& before : { next.list, alsoAfter.list }) {
            trackLeaving(next.leaving, before, list, false);
        }
        next.list = made.list;
        next.signature = made.signature;
        if (m_State.list.isEmpty()) {
            next.notices = m_State.notices; // that the last account is gone, if nobody has read it yet
        }
    } catch (const Refusal& refusal) {
        return refusal.code;
    }
    if (!save(next)) {
        return "not_saved";
    }

    m_State = next;
    m_Others.clear();
    m_Sent.clear();
    m_UpToDate.clear();
    m_Floor = 0;
    sendToAll();
    return {};
}

void Account::create()
{
    if (!begin(false, false)) {
        return;
    }
    const Secret words = newWords();
    State next;
    next.device = randomBytes(32);
    next.seed = randomBytes(16);
    next.sheetUnsaved = true;
    inBackground([=]() {
        try {
            return accountKey(words, next.seed);
        } catch (const Refusal&) {
            return Secret();
        }
    }, [=](const Secret& key) {
        if (key.isEmpty()) {
            finish("no_memory");
            return;
        }
        QJsonObject list { { "version", 1 }, { "devices", QJsonArray() }, { "removed", QJsonArray() }, { "links", QJsonArray() },
                           { "recovery_check", recoveryCheck(recoveryKey(next.seed)) } };
        (void)addDevice(list, selfAs(next.device), next.seed);
        const QString error = commit(next, list, key);
        if (error.isEmpty()) {
            emit sheetMade(QString::fromLatin1(words), recoveryCode(next.seed));
        }
        finish(error);
    });
}

void Account::remove(const QString& key, const QString& words)
{
    if (!begin(true, false)) {
        return;
    }
    edit(words, KeyChange::NewSeed, false, [=](QJsonObject& list) -> QString {
        if (deviceOf(list, key).isEmpty()) {
            return "unknown_device";
        }
        if (key == ownEntryIn(list)["key"].toString()) {
            return "this_device";
        }
        removeDevices(list, [&](const QJsonObject& device) { return device["key"] == key; });
        return {};
    });
}

void Account::changeWords(const QString& words)
{
    if (begin(true, false)) {
        edit(words, KeyChange::NewWords, false, [](QJsonObject&) { return QString(); });
    }
}

void Account::leave()
{
    if (available()) {
        erase("no_account");
        emit changed();
    }
}

QVariantList Account::questions() const
{
    QVariantList questions;
    const auto other = m_Others.constFind(trustedOther());
    if (other == m_Others.constEnd()) {
        return questions;
    }
    const QJsonObject mine = list();
    const QJsonObject theirs = readList(other->list.list);
    const MergeAsks asks = mergeAsks(mine, theirs);
    const auto add = [&](const QJsonObject& device, bool added, const QJsonObject& replaces) {
        const QString key = device["key"].toString();
        questions.append(QVariantMap {
            { "key", key },
            { "name", device["name"].toString() },
            { "kind", device["kind"].toString() },
            { "added", added },
            { "replaces", replaces["name"].toString() },
            { "stays", m_Answered == other->list.list && m_Answers.contains(key) ? QVariant(m_Answers[key]) : QVariant() },
        });
    };
    QStringList replaced;
    for (const QString& key : asks.added) {
        const QJsonObject device = deviceOf(theirs, key);
        const QJsonObject old = device.contains("certificate") ? withCertificate(mine, device["certificate"]) : QJsonObject();
        replaced.append(old["key"].toString());
        add(device, true, old);
    }
    for (const QString& key : asks.removed) {
        if (!replaced.contains(key)) { // one question with the new key of the same computer
            add(deviceOf(mine, key), false, {});
        }
    }
    return questions;
}

void Account::answer(const QString& key, bool stays)
{
    const auto other = m_Others.constFind(trustedOther());
    if (other == m_Others.constEnd()) {
        return;
    }
    if (m_Answered != other->list.list) {
        m_Answered = other->list.list;
        m_Answers.clear();
    }
    m_Answers[key] = stays;
    const QJsonObject mine = list();
    const QJsonObject device = deviceOf(readList(other->list.list), key);
    const QJsonObject old = deviceOf(mine, key).isEmpty() && device.contains("certificate") ? withCertificate(mine, device["certificate"]) : QJsonObject();
    if (!old.isEmpty()) {
        m_Answers[old["key"].toString()] = !stays;
    }
    emit changed();
}

void Account::merge(const QString& typed, const QString& typedTheirs)
{
    if (!begin(true, false)) {
        return;
    }
    Secret words, theirWords;
    try {
        words = normalizeWords(typed);
        theirWords = typedTheirs.isEmpty() ? words : normalizeWords(typedTheirs);
    } catch (const Refusal& refusal) {
        finish(refusal.code);
        return;
    }

    gather([=]() {
        if (!conflict() || state() != "member") {
            finish(state() != "member" ? state() : "nothing_to_merge");
            return;
        }
        // One of the two may be known to somebody
        makeKeys(words, theirWords, words == theirWords ? words : newWords(), randomBytes(16), [this](const Keys& keys) { applyMerge(keys, false); });
    });
}

// shown: the person has the new words, if there are any
void Account::applyMerge(const Keys& keys, bool shown)
{
    if (m_State.list != keys.before || !m_Others.contains(keys.host) || m_Others[keys.host].list.list != keys.theirList) {
        finish(keys.host.isEmpty() ? "no_match" : "list_changed"); // no_match: other words, or a list that a computer made up
        return;
    }
    // Only this one is asked about, now that it is known to be real
    const Other other = m_Others[keys.host];
    m_Others = { { keys.host, other } };

    State next = m_State;
    QString error;
    try {
        const QJsonObject theirs = readList(other.list.list);
        Merged merged = mergeLists(list(), theirs, m_Answered == other.list.list ? m_Answers : QMap<QString, bool>());
        const bool newWords = merged.signer == "new" && keys.nextWords != keys.words;
        if (shown && !newWords) {
            throw Refusal { "list_changed" }; // the words that the person wrote down would be wrong
        }
        if (newWords && !shown) {
            m_Pending = [this, words = keys.words, theirWords = keys.theirWords, nextWords = keys.nextWords, nextSeed = keys.nextSeed]() {
                makeKeys(words, theirWords, nextWords, nextSeed, [this](const Keys& keys) { applyMerge(keys, true); });
            };
            emit sheetMade(QString::fromLatin1(keys.nextWords), recoveryCode(keys.nextSeed));
            return;
        }

        Secret signer = keys.mine;
        if (merged.signer == "theirs") {
            signer = keys.theirs;
            next.seed = openSecret("seed", next.device, raw(ownEntryIn(theirs)["seed"].toString()));
        }
        else if (merged.signer == "new") {
            signer = keys.next;
            next.seed = keys.nextSeed;
            append(merged.list, "links", signLink(keys.theirs, publicOf(KeyType::Sign, signer)), MAX_LINKS);
            if (keys.theirs != keys.mine) {
                append(merged.list, "links", signLink(keys.mine, publicOf(KeyType::Sign, signer)), MAX_LINKS);
            }
        }
        if (merged.signer != "mine") {
            next.sheetUnsaved = !newWords; // with new words, confirmWords() was for the whole sheet
        }
        sealForAll(merged.list, next.seed);
        merged.list["version"] = qMax(merged.list["version"].toInteger(), m_Floor + 1);
        next.merged.append(hex(sha256(other.list.list)));
        next.merged = next.merged.mid(qMax(0, int(next.merged.size()) - MAX_LINKS));
        error = commit(next, merged.list, signer, other.list);
        if (error.isEmpty() && merged.signer != "mine" && !newWords) {
            const bool theirWords = merged.signer == "theirs" && keys.words != keys.theirWords;
            emit sheetMade(theirWords ? QString::fromLatin1(keys.theirWords) : QString(), recoveryCode(next.seed));
        }
    } catch (const Refusal& refusal) {
        error = refusal.code;
    }
    finish(error);
}

void Account::setJoin(const QVariantMap& values)
{
    m_Join = values;
    emit changed();
}

void Account::showCode()
{
    if (!begin(true, true)) {
        return;
    }
    m_Showing.reset();
    setJoin({ { "state", "connecting" } });
    if (!m_Busy) {
        return; // whoever heard of it has left
    }
    gather([this]() {
        if (m_Join["state"] != "connecting") {
            finish("cancelled");
            return;
        }
        if (!obstacle().isEmpty()) {
            setJoin({});
            finish(obstacle());
            return;
        }
        const Secret code = newJoinCode();
        const JoinKeys keys = joinKeys(code);
        m_Showing.reset(new Showing { { code, {}, {}, false, {} }, keys, { nullptr, [](MailboxListener* listener) { listener->deleteLater(); } }, {}, {}, {} });
        m_Showing->unreached = m_Unreached;
        m_Showing->listener.reset(new MailboxListener(m_Config.mailbox, keys.listen, [this](const QByteArray& envelope) { return answerJoin(envelope); }));
        connect(m_Showing->listener.get(), &MailboxListener::listening, this, [this, listener = m_Showing->listener.get()]() {
            if (m_Showing && m_Showing->listener.get() == listener && !m_Showing->since) {
                m_Showing->since = startWatch();
                setJoin({ { "state", "code" }, { "code", printed(m_Showing->session.code) }, { "unreached", m_Showing->unreached } });
            }
        });
        m_Tick.start();
        finish();
    });
}

// What comes to the address behind the code
QByteArray Account::answerJoin(const QByteArray& envelope)
{
    if (!m_Showing || !m_Showing->since || m_State.list.isEmpty()) {
        return {};
    }
    JoinShown& session = m_Showing->session;
    const qint64 now = elapsed(*m_Showing->since);
    const bool ended = session.ended(now);
    QByteArray answer;
    QVariantMap shown; // last, as whoever hears of it may end the session
    QString failed;
    try {
        QByteArray text;
        const QJsonObject message = parse(openShared(JOIN, m_Showing->keys.request, envelope));
        const JoinStep step = session.receive(now, envelope);
        if (step.code == "waiting" && session.waiting.isEmpty()) {
            const QJsonObject asked = message["device"].toObject();
            QJsonObject& device = m_Showing->device;
            for (const char* field : { "kind", "name", "certificate", "key", "topic" }) {
                if (asked.contains(QLatin1String(field)) && (asked["kind"] == "host" || strcmp(field, "topic"))) {
                    device[QLatin1String(field)] = asked[QLatin1String(field)];
                }
            }
            session.waiting = write({ { "reply_to", message["id"] }, { "code", "waiting" }, { "nonce", hex(randomBytes(32)) }, { "account", key() } });
            shown = { { "state", "opening" } }; // the code is used
        }
        if (step.code == "joined") {
            text = m_Showing->joined;
            const QString key = m_Showing->device["key"].toString();
            if (m_Showing->device["kind"] == "host" && !m_Located.contains(key) && !m_Joining.contains(key)) {
                m_Joining[key] = startWatch(); // it listens only once it has this
            }
        }
        else if (step.code == "waiting") {
            text = session.waiting;
            if (!step.check.isEmpty() && m_Join["state"] == "opening") {
                const QJsonObject& device = m_Showing->device;
                shown = { { "state", "compare" }, { "digits", step.check }, { "name", device["name"].toString() }, { "kind", device["kind"].toString() },
                          { "replaces", withCertificate(list(), device["certificate"])["name"].toString() }, { "unreached", m_Showing->unreached } };
            }
        }
        else {
            text = write({ { "reply_to", message["id"] }, { "code", "refused" } });
            if (!ended) {
                failed = session.approvedAt ? "check_device" : "interrupted";
            }
        }
        answer = sealShared(JOIN, m_Showing->keys.answer, text);
    } catch (const Refusal&) {
        return {}; // of somebody without the code
    }
    if (!failed.isEmpty()) {
        if (failed == "check_device") {
            m_State.notices.append(QJsonObject { { "what", "used_code" }, { "name", m_Showing->device["name"] }, { "kind", m_Showing->device["kind"] } });
            save(m_State);
        }
        endShowing(failed);
    }
    else if (!shown.isEmpty()) {
        setJoin(shown);
    }
    return answer;
}

// The code is spent. Its address still answers, that it refuses
void Account::endShowing(const QString& reason)
{
    m_Showing->session.over = true;
    setJoin({ { "state", "failed" }, { "reason", reason }, { "name", m_Showing->device["name"].toString() } });
}

void Account::tick()
{
    const auto joining = m_Joining;
    for (auto it = joining.begin(); it != joining.end(); ++it) {
        const QJsonObject host = m_State.list.isEmpty() ? QJsonObject() : deviceOf(list(), it.key());
        if (host.isEmpty() || elapsed(it.value()) >= APPROVED_SECONDS) {
            m_Joining.remove(it.key());
        }
        else if (!m_Rung.contains(it.key()) || m_Config.steady() - m_Rung[it.key()] >= JOINING_SECONDS) {
            ring(host);
        }
    }

    if (!m_Showing) {
        if (m_Joining.isEmpty()) {
            m_Tick.stop();
        }
    }
    else if (m_Showing->since && elapsed(*m_Showing->since) >= JOIN_SECONDS + APPROVED_SECONDS) {
        m_Showing.reset();
    }
    else if (m_Showing->since && !m_Showing->session.over && m_Showing->session.ended(elapsed(*m_Showing->since))) {
        if (m_Showing->session.approvedAt) {
            m_Showing.reset();
            setJoin({});
        }
        else {
            endShowing("expired");
        }
    }
}

void Account::approve(const QString& words)
{
    if (!begin(true, false)) {
        return;
    }
    if (m_Join["state"] != "compare") {
        finish("join_ended");
        return;
    }
    edit(words, KeyChange::None, true, [this](QJsonObject& list) -> QString {
        // Right before it signs
        if (!m_Showing || m_Showing->session.ended(elapsed(*m_Showing->since))) {
            return "join_ended";
        }
        if (parse(m_Showing->session.waiting)["account"] != list["key"]) {
            endShowing("account_changed");
            return "join_ended";
        }
        const QJsonValue key = m_Showing->device["key"];
        const QJsonArray gone = list["removed"].toArray();
        if (!deviceOf(list, key.toString()).isEmpty() || std::any_of(gone.begin(), gone.end(), [&](const QJsonValue& entry) { return entry["key"] == key; })) {
            endShowing("used_key"); // it would not be a device of the list
            return "join_ended";
        }
        return addDevice(list, m_Showing->device, m_State.seed);
    }, [this]() {
        m_Showing->session.approvedAt = elapsed(*m_Showing->since);
        m_Showing->joined = write({ { "reply_to", parse(m_Showing->session.join)["id"] }, { "code", "joined" },
                                    { "list", QString::fromLatin1(m_State.list.toBase64()) }, { "signature", hex(m_State.signature) } });
        setJoin({ { "state", "approved" }, { "name", m_Showing->device["name"].toString() }, { "kind", m_Showing->device["kind"].toString() },
                  { "adding", m_Showing->device["kind"] == "host" } });
    });
}

void Account::cancelJoin()
{
    if (m_Typing) {
        m_Typing.reset();
        m_Generation++;
    }
    m_Showing.reset();
    setJoin({});
}

void Account::enterCode(const QString& typed)
{
    if (!begin(false, true)) {
        return;
    }
    Secret code;
    try {
        code = normalizeCode(typed, 20);
    } catch (const Refusal& refusal) {
        finish(refusal.code);
        return;
    }
    m_Typing.reset(new Typing { { code, {}, randomBytes(32), randomBytes(32), {}, false }, joinKeys(code), startWatch() });
    m_Typing->session.join = write({ { "type", "join" }, { "id", hex(randomBytes(16)) }, { "commit", joinCommit(m_Typing->session.nonce) },
                                     { "device", selfAs(m_Typing->session.device) } });
    sendJoin();
    setJoin({ { "state", "looking" } });
    finish();
}

// Repeats itself until the join ends
void Account::sendJoin()
{
    if (elapsed(m_Typing->since) >= JOIN_SECONDS + APPROVED_SECONDS) {
        endTyping("expired");
        return;
    }
    const JoinTyped& session = m_Typing->session;
    const QByteArray text = session.waiting.isEmpty() ? session.join
        : write({ { "type", "open" }, { "id", parse(session.join)["id"] }, { "nonce", hex(session.nonce) } });
    m_Mailbox.post(topicOf(m_Typing->keys.listen), sealShared(JOIN, m_Typing->keys.request, text), guarded([this](int status, const QByteArray& body) {
        if (status == 200) {
            receiveJoin(body);
        }
        else if (status != 429 && m_Typing->session.waiting.isEmpty() && ++m_Typing->misses == JOIN_MISSES) {
            endTyping(status == 404 ? "nobody" : MailboxClient::statusCode(status)); // nobody: a wrong or old code, or the other side is gone
        }
        if (m_Typing && m_Typing->list.list.isEmpty()) {
            QTimer::singleShot(status == 429 ? LIMITED_INTERVAL_MS : JOIN_INTERVAL_MS, this, guarded([this]() { sendJoin(); }));
        }
    }));
}

void Account::receiveJoin(const QByteArray& envelope)
{
    JoinStep step;
    try {
        step = m_Typing->session.receive(envelope);
    } catch (const Refusal&) {
        return; // not from the other side
    }
    if (step.code == "waiting") {
        if (m_Join["state"] == "looking") {
            setJoin({ { "state", "compare" }, { "digits", step.check } });
        }
    }
    else if (step.code == "accepted") {
        m_Typing->list = step.list; // kept until the person has compared
        useJoined();
    }
    else {
        endTyping("interrupted");
    }
}

void Account::endTyping(const QString& reason)
{
    m_Typing.reset();
    m_Generation++;
    setJoin({ { "state", "failed" }, { "reason", reason } });
}

void Account::confirmDigits()
{
    if (m_Typing && m_Join["state"] == "compare") {
        m_Typing->confirmed = true;
        setJoin({ { "state", "waiting" } });
        if (m_Typing) { // whoever heard of it may have cancelled
            useJoined();
        }
    }
}

void Account::useJoined()
{
    if (!m_Typing->confirmed || m_Typing->list.list.isEmpty()) {
        return;
    }
    State next;
    next.device = m_Typing->session.device;
    next.list = m_Typing->list.list;
    next.signature = m_Typing->list.signature;
    next.notices = m_State.notices;
    // It opens: the join checked it
    next.seed = openSecret("seed", next.device, raw(deviceOf(readList(next.list), hex(publicOf(KeyType::Agree, next.device)))["seed"].toString()));
    if (!save(next)) {
        endTyping("not_saved");
        return;
    }
    m_Typing.reset();
    m_Generation++;
    m_State = next;
    setJoin({ { "state", "joined" } });
    refresh();
}

void Account::askRecovery(const QString& topic, const Secret& recoveryKey, const Secret& accountKey, const Secret& device,
                          std::function<void(const JoinStep&)> done)
{
    const QJsonObject request = recoveryRequest(accountKey, publicOf(KeyType::Agree, device));
    m_Mailbox.post(topic, sealShared(RECOVERY, recoveryKeys(recoveryKey).request, write(request)), guarded([=](int status, const QByteArray& body) {
        JoinStep step { MailboxClient::statusCode(status), {}, {} };
        if (status == 200) {
            try {
                step = recoveryAnswer(device, hex(publicOf(KeyType::Sign, accountKey)), request["id"].toString(), body);
            } catch (const Refusal&) {
                step.code = "no_answer"; // somebody else listens there too
            }
        }
        done(step);
    }));
}

void Account::recover(const QString& code, const QString& typed)
{
    if (!begin(false, true)) {
        return;
    }
    State next;
    Secret words;
    try {
        next.seed = readRecoveryCode(code);
        words = normalizeWords(typed);
    } catch (const Refusal& refusal) {
        finish(refusal.code);
        return;
    }
    next.device = randomBytes(32);
    const Secret recovery = recoveryKey(next.seed);
    inBackground([words, seed = next.seed]() {
        try {
            return accountKey(words, seed);
        } catch (const Refusal&) {
            return Secret();
        }
    }, [=](const Secret& key) {
        if (key.isEmpty()) {
            finish("no_memory");
            return;
        }
        askRecovery(topicOf(recoveryKeys(recovery).listen), recovery, key, next.device, [=](const JoinStep& first) {
            if (first.code != "recovered") {
                finish(first.code);
                return;
            }
            // That host may have missed a change
            const auto hosts = devicesOf(readList(first.list.list), "host");
            const auto left = std::make_shared<int>(int(hosts.size()));
            const auto best = std::make_shared<Signed>(first.list);
            for (const QJsonObject& host : hosts) {
                askRecovery(host["topic"].toString(), recovery, key, next.device, [=](const JoinStep& step) {
                    if (step.code == "recovered" && versionOf(readList(step.list.list)) > versionOf(readList(best->list))) {
                        *best = step.list;
                    }
                    if (--*left > 0) {
                        return;
                    }
                    State after = next;
                    after.list = best->list;
                    QJsonObject list = readList(best->list);
                    QString error;
                    try {
                        error = addDevice(list, selfAs(next.device), next.seed);
                        list["version"] = list["version"].toInteger() + 1;
                        if (error.isEmpty()) {
                            error = commit(after, list, key);
                        }
                    } catch (const Refusal& refusal) {
                        error = refusal.code;
                    }
                    finish(error);
                });
            }
        });
    });
}
