#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QUrl>

#include <optional>

struct Update
{
    QString version;
    QUrl url;
    qint64 size = 0;
    QByteArray sha256;

    // Whether the file is the one the feed describes
    bool matches(const QString& path) const;
};

// What packaging/sign-update.sh writes
namespace UpdateFeed
{
    // The update, if the feed is signed with one of the keys (Ed25519, raw), meant for this product and system, and
    // newer than currentVersion. An old feed that is sent again therefore offers nothing.
    std::optional<Update> read(const QByteArray& feed, const QByteArray& signature, const QList<QByteArray>& keys,
                               const QString& homepage, const QString& currentVersion);
}
