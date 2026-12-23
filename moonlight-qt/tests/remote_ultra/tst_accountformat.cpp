// The client's account format against the vectors that every implementation must pass
#include "accountvectors.h"
#include "runner.h"

using namespace AccountFormat;

class TestAccountFormat : public QObject
{
    Q_OBJECT

private slots:
    void words_data() { rows("codes", "words"); }
    void words()
    {
        run([](const QJsonObject& row) { QCOMPARE(QString(normalizeWords(row["input"].toString())), row["expect"].toString()); });
    }

    void bothListsAreComplete()
    {
        for (const char* path : { ":/remote_ultra/account-words.txt", ":/remote_ultra/account-words-pt.txt" }) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            for (const QByteArray& word : file.readAll().simplified().split(' ')) {
                QCOMPARE(normalizeWords(QString("river candy %1 oxygen madrinha").arg(QString(word))), "river candy " + word + " oxygen madrinha");
            }
        }
    }

    void drawnWordsAreOfTheLanguage()
    {
        for (const bool portuguese : { false, true }) {
            QFile file(portuguese ? ":/remote_ultra/account-words-pt.txt" : ":/remote_ultra/account-words.txt");
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto list = file.readAll().simplified().split(' ');
            const Secret drawn = drawWords(portuguese);
            QCOMPARE(normalizeWords(drawn), drawn);
            for (const QByteArray& word : drawn.split(' ')) {
                QVERIFY(list.contains(word));
            }
        }
    }

    void accountKeys_data() { rows("codes", "account"); }
    void accountKeys()
    {
        run([](const QJsonObject& row) {
            const Secret key = accountKey(normalizeWords(row["words"].toString()), bytes(row, "seed"));
            QCOMPARE(hex(key), row["private"].toString());
            QCOMPARE(hex(publicOf(KeyType::Sign, key)), row["key"].toString());
        });
    }

    void recoveryCodes_data() { rows("codes", "recovery"); }
    void recoveryCodes()
    {
        run([](const QJsonObject& row) {
            QCOMPARE(hex(readRecoveryCode(row["input"].toString())), row["seed"].toString());
            QCOMPARE(recoveryCode(bytes(row, "seed")), row["printed"].toString());
        });
    }

    void joinCodes_data() { rows("codes", "join"); }
    void joinCodes()
    {
        run([](const QJsonObject& row) { QCOMPARE(QString(normalizeCode(row["input"].toString(), 20)), row["expect"].toString()); });
    }

    void newJoinCodeIsAccepted()
    {
        const Secret code = newJoinCode();
        QCOMPARE(normalizeCode(printed(code), 20), code);
        QVERIFY(newJoinCode() != code);
    }

    void sealing()
    {
        const QJsonObject row = vectors("envelope")["seal"].toArray()[0].toObject();
        QCOMPARE(hex(sealDevice(bytes(row, "from"), bytes(row, "to"), row["text"].toString().toUtf8(), bytes(row, "nonce"))), row["envelope"].toString());
    }

    void opening_data() { rows("envelope", "open"); }
    void opening()
    {
        run([](const QJsonObject& row) {
            const Opened opened = openDevice(bytes(row, "private"), envelopeOf(row));
            QCOMPARE(opened.sender, row["sender"].toString());
            QCOMPARE(opened.text, row["text"].toString().toUtf8());
        });
    }

    void answers_data() { rows("envelope", "answer"); }
    void answers()
    {
        run([](const QJsonObject& row) {
            QCOMPARE(readAnswer(bytes(row, "private"), row["host"].toString(), row["id"].toString(), envelopeOf(row))["code"], row["expect"]);
        });
    }

    void secrets_data() { rows("envelope", "secret"); }
    void secrets()
    {
        run([](const QJsonObject& row) {
            const QByteArray type = row["type"].toString().toLatin1();
            const Secret opened = openSecret(type, bytes(row, "private"), bytes(row, "sealed"));
            QCOMPARE(hex(opened), row["secret"].toString());
            QCOMPARE(hex(sealSecret(type, opened, publicOf(KeyType::Agree, bytes(row, "private")), bytes(row, "ephemeral"))), row["sealed"].toString());
        });
    }

    void addresses()
    {
        const QJsonObject row = vectors("envelope")["addresses"].toObject();
        const auto usable = usableAddresses(row["given"]);
        QCOMPARE(usable.size(), row["usable"].toInt());
        for (int i = 0; i < usable.size(); i++) {
            QCOMPARE(usable[i].ip.toString(), row["given"][i]["ip"].toString());
            QCOMPARE(int(usable[i].port), row["given"][i]["port"].toInt());
        }

        QJsonArray many;
        for (int i = 0; i <= MAX_ADDRESSES; i++) {
            many.append(row["given"][0]);
        }
        QCOMPARE(usableAddresses(many).size(), MAX_ADDRESSES);
        // Forms that only some programs read
        QVERIFY(usableAddresses(QJsonArray { QJsonObject { { "ip", "127.1" }, { "port", 1 } }, QJsonObject { { "ip", "0x7f000001" }, { "port", 1 } } }).isEmpty());
    }

    void judging_data() { rows("list", "judge"); }
    void judging()
    {
        run([](const QJsonObject& row) {
            const QJsonValue mine = row["mine"]["list"];
            const QByteArray list = row["list_hex"].isString() ? bytes(row, "list_hex") : row["list"].toString().toUtf8() + QByteArray(row["spaces"].toInt(), ' ');
            QString code;
            try {
                code = judgeList(row["mine"]["key"].toString(), mine.isString() ? vectors("list")["lists"][mine.toString()].toString().toUtf8() : QByteArray(),
                                 list, bytes(row, "signature"));
            } catch (const Refusal& refusal) {
                code = refusal.code;
            }
            QCOMPARE(code, row["expect"].toString());
        });
    }

    void mayMerge_data() { rows("list", "may_merge"); }
    void mayMerge()
    {
        run([](const QJsonObject& row) {
            const Secret own = QByteArray("our private key");
            const Secret key = mergeKey(row["key"].toString(), own, bytes(row, "private"), normalizeWords(row["words"].toString()),
                                        { row["list"].toString().toUtf8(), bytes(row, "signature") });
            QCOMPARE(!key.isEmpty(), row["expect"].toBool());
            if (!key.isEmpty() && key != own) {
                QCOMPARE(publicOf(KeyType::Sign, key), bytes(parse(row["list"].toString().toUtf8()), "key"));
            }
        });
    }

    void merging_data() { rows("list", "merge"); }
    void merging()
    {
        run([](const QJsonObject& row) {
            const QJsonObject mine = readList(row["mine"].toString().toUtf8());
            const QJsonObject theirs = readList(row["theirs"].toString().toUtf8());
            const MergeAsks asks = mergeAsks(mine, theirs);
            QCOMPARE(QJsonArray::fromStringList(asks.added), row["ask"]["added"].toArray());
            QCOMPARE(QJsonArray::fromStringList(asks.removed), row["ask"]["removed"].toArray());
            QCOMPARE(asks.nothing, row["ask"]["nothing"].toBool());
            const QJsonObject expect = row["expect"].toObject();
            if (expect.isEmpty()) {
                return;
            }

            QMap<QString, bool> stays;
            const QJsonObject given = row["stays"].toObject();
            for (auto it = given.begin(); it != given.end(); ++it) {
                stays[it.key()] = it.value().toBool();
            }
            QString error;
            Merged merged;
            try {
                merged = mergeLists(mine, theirs, stays);
            } catch (const Refusal& refusal) {
                error = refusal.code;
            }
            QCOMPARE(error, expect["error"].toString());
            if (!error.isEmpty()) {
                return;
            }
            const auto keys = [](const QJsonValue& entries) {
                QStringList keys;
                for (const QJsonValue& entry : entries.toArray()) {
                    keys.append(entry.isString() ? entry.toString() : entry["key"].toString());
                }
                keys.sort();
                return keys;
            };
            QCOMPARE(merged.list["version"], expect["version"]);
            QCOMPARE(merged.signer, expect["signer"].toString());
            QCOMPARE(keys(merged.list["devices"]), keys(expect["devices"]));
            QCOMPARE(keys(merged.list["removed"]), keys(expect["removed"]));
            QCOMPARE(merged.list["links"].toArray().size(), expect["links"].toInt());
            if (expect.contains("first_link")) {
                QCOMPARE(merged.list["links"][0]["from"], expect["first_link"]);
            }
            for (const QJsonObject& device : devicesOf(merged.list)) {
                const QJsonObject ours = deviceOf(mine, device["key"].toString());
                QVERIFY(ours.isEmpty() || ours == device);
            }
        });
    }

    void joinKeysAndDigits()
    {
        const QJsonObject join = vectors("join");
        const JoinKeys keys = joinKeys(normalizeCode(join["keys"]["code"].toString(), 20));
        QCOMPARE(hex(keys.listen), join["keys"]["listen"].toString());
        QCOMPARE(hex(keys.request), join["keys"]["request"].toString());
        QCOMPARE(hex(keys.answer), join["keys"]["answer"].toString());
        QCOMPARE(topicOf(keys.listen), join["keys"]["topic"].toString());
        QCOMPARE(joinCommit(raw(join["commit"]["nonce"].toString())), join["commit"]["commit"].toString());
        const QJsonValue check = join["check"];
        QCOMPARE(joinCheck(check["join"].toString().toUtf8(), check["waiting"].toString().toUtf8(), raw(check["nonce"].toString())), check["check"].toString());
    }

    void showingACode_data() { rows("join", "receive"); }
    void showingACode()
    {
        QFETCH(QJsonObject, row);
        JoinShown session;
        session.code = normalizeCode(row["code"].toString(), 20);
        session.waiting = row["waiting"].toString().toUtf8();
        steps(row, [&](const QJsonObject& step) {
            session.approvedAt = step["approved_at"].isUndefined() ? std::optional<qint64>() : step["approved_at"].toInteger();
            return session.receive(step["at"].toInteger(), bytes(step, "envelope"));
        });
    }

    void typingACode_data() { rows("join", "answer"); }
    void typingACode()
    {
        QFETCH(QJsonObject, row);
        JoinTyped session;
        session.code = normalizeCode(row["code"].toString(), 20);
        session.join = row["join"].toString().toUtf8();
        session.nonce = bytes(row, "nonce");
        session.device = bytes(row, "private");
        steps(row, [&](const QJsonObject& step) { return session.receive(bytes(step, "envelope")); });
    }

    void recoveryKeysAndAddress()
    {
        const QJsonObject keys = vectors("recovery")["keys"].toObject();
        QCOMPARE(hex(recoveryKey(bytes(keys, "seed"))), keys["recovery"].toString());
        QCOMPARE(recoveryCheck(bytes(keys, "recovery")), keys["check"].toString());
        const RecoveryKeys made = recoveryKeys(bytes(keys, "recovery"));
        QCOMPARE(hex(made.listen), keys["listen"].toString());
        QCOMPARE(hex(made.request), keys["request"].toString());
        QCOMPARE(topicOf(made.listen), keys["topic"].toString());
    }

    // The host's side, which the client's tests have a small one of
    void recoveryAtAHost_data() { rows("recovery", "receive"); }
    void recoveryAtAHost()
    {
        run([](const QJsonObject& row) {
            QCOMPARE(recoveryReceive(bytes(row, "private"), row["key"].toString(), row["list"].toString().toUtf8(), envelopeOf(row)).code, row["expect"].toString());
        });
    }

    void recoveryAnswers_data() { rows("recovery", "answer"); }
    void recoveryAnswers()
    {
        run([](const QJsonObject& row) {
            QCOMPARE(recoveryAnswer(bytes(row, "private"), row["key"].toString(), row["id"].toString(), envelopeOf(row)).code, row["expect"].toString());
        });
    }

    void namesAreMadeToFit()
    {
        QCOMPARE(fitName(QString::fromUtf8("Ana\xe2\x80\xae\n's PC ")), QString("Ana's PC"));
        QCOMPARE(fitName(QString(70, u'\u00e9')).toUtf8().size(), MAX_NAME);
        QCOMPARE(fitName("\n"), QString("?"));
    }

private:
    // A row is right with its values, or refused with its error
    template<typename Check> static void run(Check check)
    {
        QFETCH(QJsonObject, row);
        QString error;
        try {
            check(row);
        } catch (const Refusal& refusal) {
            error = refusal.code;
        }
        if (!QTest::currentTestFailed()) {
            QCOMPARE(error, row["error"].toString());
        }
    }

    template<typename Receive> static void steps(const QJsonObject& row, Receive receive)
    {
        for (const QJsonValue& step : row["steps"].toArray()) {
            JoinStep result;
            QString error;
            try {
                result = receive(step.toObject());
            } catch (const Refusal& refusal) {
                error = refusal.code;
            }
            const QByteArray name = step["name"].toString().toUtf8();
            QVERIFY2(error == step["error"].toString(), name);
            QVERIFY2(result.code == step["expect"].toString(), name);
            QVERIFY2(result.check == step["check"].toString(), name);
        }
    }
};

REGISTER_TEST(TestAccountFormat)
#include "tst_accountformat.moc"
