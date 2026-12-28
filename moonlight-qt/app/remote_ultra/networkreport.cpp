#include "networkreport.h"

#include <QClipboard>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>

#define LOCK_TIMEOUT_MS 5000
#define LOCK_POLL_MS 50

using Kind = ConnectionPath::Kind;

// Words, so that the file explains itself
static const QMap<Kind, QString> PATH_NAMES {
    { Kind::NotChecked, "unknown" },
    { Kind::LocalNetwork, "local" },
    { Kind::InternetIPv4, "ipv4" },
    { Kind::InternetIPv6, "ipv6" },
    { Kind::Vpn, "vpn" },
    { Kind::Tunnel, "tunnel" },
    { Kind::NotReachable, "unreachable" },
};

// The host chooses this text, which could hold anything
static QString knownNetwork(const QString& hostNetwork)
{
    static const QRegularExpression known("\\A1;v4=(mapped|manual|cgnat|unmapped|off);v6=(pinholed|unverified|none)\\z");
    return known.match(hostNetwork).hasMatch() ? hostNetwork : QString();
}

static QByteArray encode(const NetworkReport::Attempt& attempt)
{
    QJsonObject line {
        { "time", QDateTime::fromSecsSinceEpoch(attempt.time).toUTC().toString(Qt::ISODate) },
        { "path", PATH_NAMES.value(attempt.path) },
        { "hostNetwork", knownNetwork(attempt.hostNetwork) },
        { "continued", attempt.continued },
        { "success", attempt.succeeded() },
    };
    if (attempt.firstFrameMs) {
        line["firstFrameMs"] = *attempt.firstFrameMs;
    }
    if (!attempt.stage.isEmpty()) {
        line["stage"] = attempt.stage;
        line["error"] = attempt.error;
    }
    return QJsonDocument(line).toJson(QJsonDocument::Compact);
}

static std::optional<NetworkReport::Attempt> decode(const QByteArray& text)
{
    const QJsonObject line = QJsonDocument::fromJson(text).object();
    const QDateTime time = QDateTime::fromString(line["time"].toString(), Qt::ISODate);
    if (!time.isValid()) {
        return std::nullopt;
    }

    NetworkReport::Attempt attempt;
    attempt.time = time.toSecsSinceEpoch();
    attempt.path = PATH_NAMES.key(line["path"].toString(), Kind::NotChecked);
    attempt.hostNetwork = line["hostNetwork"].toString();
    attempt.continued = line["continued"].toBool();
    attempt.stage = line["stage"].toString();
    attempt.error = line["error"].toInt();
    if (line.contains("firstFrameMs")) {
        attempt.firstFrameMs = line["firstFrameMs"].toInt();
    }
    return attempt;
}

// Empty if the file is there but can't be read
static std::optional<QList<QByteArray>> readLines(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return file.exists() ? std::nullopt : std::make_optional(QList<QByteArray>());
    }
    QList<QByteArray> lines = file.readAll().split('\n');
    lines.removeAll(QByteArray());
    return lines;
}

// QLockFile's own wait doubles its pauses: windows that close together ask seven times in 5 s, all at the same moments, and
// on a slow disk some never get their turn
static bool acquire(QLockFile& lock)
{
    const QDeadlineTimer deadline(LOCK_TIMEOUT_MS);
    while (!lock.tryLock(0)) {
        if (lock.error() != QLockFile::LockFailedError || deadline.hasExpired()) {
            return false;
        }
        QThread::msleep(LOCK_POLL_MS);
    }
    return true;
}

void NetworkReport::Attempt::fail(const QString& where, int code)
{
    if (stage.isEmpty() && !firstFrameMs) {
        stage = where;
        error = code;
    }
}

std::optional<NetworkReport::Attempt> NetworkReport::finished(Attempt attempt, int elapsedMs)
{
    if (!attempt.succeeded() && attempt.stage.isEmpty()) {
        if (!attempt.firstFrameMs && elapsedMs < SUCCESS_MS) {
            return std::nullopt;
        }
        attempt.stage = "no video in time";
    }
    return attempt;
}

QString NetworkReport::filePath()
{
    const bool portable = QSettings::defaultFormat() == QSettings::IniFormat; // see main.cpp
    return (portable ? QDir::currentPath() : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)) +
            "/network-report.jsonl";
}

bool NetworkReport::add(const QString& path, const Attempt& attempt)
{
    QDir().mkpath(QFileInfo(path).path());

    QLockFile lock(path + ".lock");
    if (!acquire(lock)) {
        return false;
    }

    auto lines = readLines(path);
    if (!lines) {
        return false; // writing would lose what it holds
    }
    lines->append(encode(attempt));

    // Replaced as a whole, so that a crash leaves no half line
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner); // when someone streamed is their own business
    file.write(lines->mid(qMax(0, int(lines->size()) - MAX_ATTEMPTS)).join('\n') + '\n');
    return file.commit();
}

void NetworkReport::addUnreachable(bool continued)
{
    Attempt attempt;
    attempt.time = QDateTime::currentSecsSinceEpoch();
    attempt.path = Kind::NotReachable;
    attempt.continued = continued;
    attempt.fail("looking for the computer", 0);
    add(filePath(), attempt);
}

void NetworkReport::addTunnelFailure(int end)
{
    Attempt attempt;
    attempt.time = QDateTime::currentSecsSinceEpoch();
    attempt.path = Kind::Tunnel;
    attempt.fail("opening a direct path", end);
    add(filePath(), attempt);
}

QList<NetworkReport::Attempt> NetworkReport::read(const QString& path)
{
    if (!QFile::exists(path)) {
        return {}; // nor may there be a folder to lock in
    }

    // Windows can't replace a file that is open
    QLockFile lock(path + ".lock");
    acquire(lock);

    QList<Attempt> attempts;
    const auto lines = readLines(path).value_or(QList<QByteArray>());
    for (const QByteArray& line : lines) {
        if (const auto attempt = decode(line)) {
            attempts.append(*attempt);
        }
    }
    return attempts;
}

QString NetworkReport::summary(const QList<Attempt>& attempts)
{
    if (attempts.isEmpty()) {
        return tr("No stream has been recorded yet.");
    }

    struct Group
    {
        int attempts = 0;
        int successes = 0;
        QList<int> times;
        QMap<QString, int> failures;
    };
    QMap<Kind, Group> groups;
    Group continued;
    for (const Attempt& attempt : attempts) {
        Group& group = attempt.continued ? continued : groups[attempt.path];
        group.attempts++;
        if (attempt.firstFrameMs) {
            group.times.append(*attempt.firstFrameMs);
        }
        if (attempt.succeeded()) {
            group.successes++;
        }
        else {
            group.failures[attempt.stage]++;
        }
    }

    const auto describe = [](const QString& name, Group group) {
        QString line = tr("%1: %2 of %3 attempts worked").arg(name).arg(group.successes).arg(group.attempts);
        if (!group.times.isEmpty()) {
            std::sort(group.times.begin(), group.times.end());
            const double median = group.times[group.times.size() / 2] / 1000.0;
            line += "; " + tr("typical time to the first video: %1 s").arg(median, 0, 'f', 1);
        }
        if (!group.failures.isEmpty()) {
            const auto most = std::max_element(group.failures.cbegin(), group.failures.cend());
            line += "; " + tr("most common failure: %1 (%2)").arg(most.key()).arg(most.value());
        }
        return line;
    };

    const auto [oldest, newest] = std::minmax_element(attempts.begin(), attempts.end(), [](const Attempt& a, const Attempt& b) {
        return a.time < b.time;
    });
    const auto date = [](const Attempt& attempt) {
        return QDateTime::fromSecsSinceEpoch(attempt.time).date().toString(Qt::ISODate);
    };

    QStringList lines { tr("Streams from %1 to %2. One worked if video came within %3 seconds.")
                            .arg(date(*oldest), date(*newest)).arg(SUCCESS_MS / 1000) };
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        lines << describe(ConnectionPath { it.key(), {} }.text(), it.value());
    }
    if (continued.attempts > 0) {
        lines << describe(tr("Streams opened again, after a loss or a change"), continued);
    }
    return lines.join('\n');
}

QString NetworkReport::copy()
{
    const QString text = summary(read(filePath()));
    QGuiApplication::clipboard()->setText(text);
    return text;
}
