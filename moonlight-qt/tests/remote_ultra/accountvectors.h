#pragma once

#include "remote_ultra/accountformat.h"

#include <QFile>
#include <QJsonDocument>
#include <QtTest>

// tooling/account-vectors/<name>.json
inline QJsonObject vectors(const QString& name)
{
    static QMap<QString, QJsonObject> files;
    if (!files.contains(name)) {
        QFile file(QString(ACCOUNT_VECTORS) + '/' + name + ".json");
        files[name] = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    }
    return files[name];
}

// Each row is one case of the test
inline void rows(const char* file, const char* table)
{
    QTest::addColumn<QJsonObject>("row");
    const QJsonArray cases = vectors(file)[QLatin1String(table)].toArray();
    QVERIFY(!cases.isEmpty());
    for (int i = 0; i < cases.size(); i++) {
        const QJsonObject row = cases[i].toObject();
        QTest::addRow("%d %s", i + 1, qPrintable(row["name"].toString(row["input"].toString(row["words"].toString())).simplified())) << row;
    }
}

inline QByteArray bytes(const QJsonObject& row, const char* field)
{
    return AccountFormat::raw(row[QLatin1String(field)].toString());
}

inline QByteArray envelopeOf(const QJsonObject& row)
{
    return bytes(row, "envelope") + QByteArray(row["zeros"].toInt(), '\0');
}

struct Recovered
{
    QString code, id;
    QByteArray to;
};

// What a host answers to someone who recovers. account: the key it trusts
inline Recovered recoveryReceive(const AccountFormat::Secret& device, const QString& account, const QByteArray& list, const QByteArray& envelope)
{
    using namespace AccountFormat;
    const QJsonObject own = deviceOf(readList(list), hex(publicOf(KeyType::Agree, device)));
    const QJsonObject message = parse(openShared(RECOVERY, recoveryKeys(recoveryOf(own, device)).request, envelope));
    if (message["type"] != "recover" || !isHex(message["id"], 16) || !isHex(message["key"], 32) || !isHex(message["signature"], 64)) {
        throw Refusal { "malformed" };
    }
    const QByteArray to = bytes(message, "key");
    return { verify(raw(account), bytes(message, "signature"), "recover", bytes(message, "id") + to) ? "recovered" : "wrong_words", message["id"].toString(), to };
}
