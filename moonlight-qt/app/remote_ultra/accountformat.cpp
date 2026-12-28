#include "accountformat.h"

#include <QFile>
#include <QJsonDocument>
#include <QSet>
#include <QStringList>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

#include <algorithm>
#include <memory>

using namespace AccountFormat;

namespace
{
template<auto Free> struct Deleter
{
    template<typename T> void operator()(T* object) const { Free(object); }
};
using Key = std::unique_ptr<EVP_PKEY, Deleter<EVP_PKEY_free>>;
using KeyContext = std::unique_ptr<EVP_PKEY_CTX, Deleter<EVP_PKEY_CTX_free>>;
using DigestContext = std::unique_ptr<EVP_MD_CTX, Deleter<EVP_MD_CTX_free>>;
using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, Deleter<EVP_CIPHER_CTX_free>>;

constexpr char ALPHABET[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
constexpr int TAG = 16;
constexpr int NONCE = 12;

[[noreturn]] void refuse(const char* code)
{
    throw Refusal { code };
}

const uchar* in(const QByteArray& bytes)
{
    return reinterpret_cast<const uchar*>(bytes.constData());
}

uchar* out(QByteArray& bytes)
{
    return reinterpret_cast<uchar*>(bytes.data());
}

QByteArray label(const char* name)
{
    return "remote-ultra-" + QByteArray(name) + "-v1" + '\0';
}

int typeOf(KeyType type)
{
    return type == KeyType::Sign ? EVP_PKEY_ED25519 : EVP_PKEY_X25519;
}

Key privateKey(KeyType type, const QByteArray& bytes)
{
    Key key(EVP_PKEY_new_raw_private_key(typeOf(type), nullptr, in(bytes), size_t(bytes.size())));
    return key ? std::move(key) : throw Refusal { "unreadable" };
}

Key publicKey(KeyType type, const QByteArray& bytes)
{
    Key key(EVP_PKEY_new_raw_public_key(typeOf(type), nullptr, in(bytes), size_t(bytes.size())));
    return key ? std::move(key) : throw Refusal { "unreadable" };
}

Secret hmac(const QByteArray& key, const QByteArray& bytes)
{
    Secret result(QByteArray(32, Qt::Uninitialized));
    if (!HMAC(EVP_sha256(), key.constData(), int(key.size()), in(bytes), size_t(bytes.size()), out(result), nullptr)) {
        qFatal("HMAC failed");
    }
    return result;
}

// HKDF with an empty salt and one block of output
Secret derive(const QByteArray& secret, const char* name, const QByteArray& context = {})
{
    return hmac(hmac(QByteArray(32, '\0'), secret), label(name) + context + '\1');
}

// Fails for a key of low order, which would give everybody the same secret
Secret agree(const Secret& mine, const QByteArray& theirs)
{
    const Key own = privateKey(KeyType::Agree, mine);
    const Key other = publicKey(KeyType::Agree, theirs);
    const KeyContext context(EVP_PKEY_CTX_new(own.get(), nullptr));
    Secret result(QByteArray(32, Qt::Uninitialized));
    size_t length = 32;
    if (!context || EVP_PKEY_derive_init(context.get()) != 1 || EVP_PKEY_derive_set_peer(context.get(), other.get()) != 1 ||
            EVP_PKEY_derive(context.get(), out(result), &length) != 1 || length != 32) {
        refuse("unreadable");
    }
    return result;
}

QByteArray sign(const Secret& key, const char* name, const QByteArray& bytes)
{
    const Key signer = privateKey(KeyType::Sign, key);
    const DigestContext context(EVP_MD_CTX_new());
    const QByteArray message = label(name) + bytes;
    QByteArray signature(64, Qt::Uninitialized);
    size_t length = 64;
    if (!context || EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, signer.get()) != 1 ||
            EVP_DigestSign(context.get(), out(signature), &length, in(message), size_t(message.size())) != 1) {
        qFatal("Signing failed");
    }
    return signature;
}

QByteArray encrypt(const Secret& key, const QByteArray& nonce, const QByteArray& extra, const QByteArray& text)
{
    const CipherContext context(EVP_CIPHER_CTX_new());
    QByteArray sealed(text.size() + TAG, Qt::Uninitialized);
    int length = 0;
    if (!context || EVP_EncryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, in(key), in(nonce)) != 1 ||
            EVP_EncryptUpdate(context.get(), nullptr, &length, in(extra), int(extra.size())) != 1 ||
            EVP_EncryptUpdate(context.get(), out(sealed), &length, in(text), int(text.size())) != 1 ||
            EVP_EncryptFinal_ex(context.get(), out(sealed) + length, &length) != 1 ||
            EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG, TAG, out(sealed) + text.size()) != 1) {
        qFatal("Encryption failed");
    }
    return sealed;
}

Secret decrypt(const Secret& key, const QByteArray& nonce, const QByteArray& extra, const QByteArray& sealed)
{
    const CipherContext context(EVP_CIPHER_CTX_new());
    const int size = int(sealed.size()) - TAG;
    QByteArray tag = sealed.right(TAG);
    Secret text(QByteArray(qMax(size, 0), Qt::Uninitialized));
    int length = 0;
    if (size < 0 || !context || EVP_DecryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, in(key), in(nonce)) != 1 ||
            EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_TAG, TAG, tag.data()) != 1 ||
            EVP_DecryptUpdate(context.get(), nullptr, &length, in(extra), int(extra.size())) != 1 ||
            EVP_DecryptUpdate(context.get(), out(text), &length, in(sealed), size) != 1 ||
            EVP_DecryptFinal_ex(context.get(), out(text) + length, &length) != 1) {
        refuse("unreadable");
    }
    return text;
}

// English and Portuguese: no word is in both
const QList<QByteArray>& words(bool portuguese)
{
    static const auto read = [](const char* path) {
        QFile file(path);
        QList<QByteArray> words = file.open(QIODevice::ReadOnly) ? file.readAll().simplified().split(' ') : QList<QByteArray>();
        if (words.size() != 2048) {
            qFatal("%s is not complete", path);
        }
        std::sort(words.begin(), words.end());
        return words;
    };
    static const QList<QByteArray> lists[] { read(":/remote_ultra/account-words.txt"), read(":/remote_ultra/account-words-pt.txt") };
    return lists[portuguese];
}

bool isWord(const QByteArray& word)
{
    return std::binary_search(words(false).begin(), words(false).end(), word) ||
            std::binary_search(words(true).begin(), words(true).end(), word);
}

quint16 recoveryCodeCheck(const Secret& seed)
{
    const QByteArray hash = sha256(Secret(label("recovery-code") + seed));
    return quint16((uchar(hash[0]) << 8 | uchar(hash[1])) >> 4);
}

bool isCount(const QJsonValue& value, int max)
{
    const qint64 number = value.toInteger(0); // 0 for a fraction too
    return number >= 1 && number <= max;
}

bool isHidden(char16_t c)
{
    return c <= 0x1f || (c >= 0x7f && c <= 0x9f) || (c >= 0x200b && c <= 0x200f) || (c >= 0x2028 && c <= 0x202e) ||
            (c >= 0x2060 && c <= 0x206f) || c == 0xfeff;
}

bool isName(const QJsonValue& value)
{
    const QString name = value.toString();
    return !name.isEmpty() && name.isValidUtf16() && name.toUtf8().size() <= MAX_NAME &&
            std::none_of(name.begin(), name.end(), [](QChar c) { return isHidden(c.unicode()); });
}

bool isDevice(const QJsonValue& value, bool sealed = true)
{
    const QString kind = value["kind"].toString();
    if (!value.isObject() || !value["kind"].isString() || !isHex(value["key"], 32)) {
        return false;
    }
    if (kind != "client" && kind != "host") {
        return true; // of a newer version: kept, without any right
    }
    return isName(value["name"]) && readBase64(value["certificate"], MAX_CERTIFICATE) &&
            (kind == "client" ? !sealed || isHex(value["seed"], 64)
                              : isHex(value["topic"], 16) && (!sealed || isHex(value["recovery"], 80)));
}

// Without half a surrogate pair, which Qt keeps and other libraries refuse
bool isPlain(const QJsonValue& value)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (!it.key().isValidUtf16() || !isPlain(it.value())) {
                return false;
            }
        }
        return true;
    }
    const QJsonArray array = value.toArray();
    return value.toString().isValidUtf16() && std::all_of(array.begin(), array.end(), isPlain);
}

// A device that asks to join
bool isJoiner(const QJsonValue& device)
{
    const QString kind = device["kind"].toString();
    if ((kind != "client" && kind != "host") || !isDevice(device, false)) {
        return false;
    }
    try {
        agree(QByteArray(32, '\1'), raw(device["key"].toString()));
    } catch (const Refusal&) {
        return false; // no secret can be sealed for it
    }
    return isCertificate(device["certificate"].toString());
}

bool allOf(const QJsonValue& value, int max, bool (*valid)(const QJsonValue&))
{
    const QJsonArray array = value.toArray();
    return value.isArray() && array.size() <= max && std::all_of(array.begin(), array.end(), valid);
}

bool isUnique(const QJsonArray& entries, const char* field)
{
    QJsonArray seen;
    for (const QJsonValue& entry : entries) {
        const QJsonValue value = entry[QLatin1String(field)];
        if (seen.contains(value)) {
            return false;
        }
        if (!value.isUndefined()) {
            seen.append(value);
        }
    }
    return true;
}

QSet<QString> keysOf(const QJsonArray& entries)
{
    QSet<QString> keys;
    for (const QJsonValue& entry : entries) {
        keys.insert(entry["key"].toString());
    }
    return keys;
}

// One entry for each id: the last one, at the place of the first
template<typename Id> QJsonArray unite(std::initializer_list<QJsonArray> arrays, Id id)
{
    QJsonArray all;
    QMap<QString, int> places;
    for (const QJsonArray& array : arrays) {
        for (const QJsonValue& entry : array) {
            const QString key = id(entry);
            if (places.contains(key)) {
                all[places[key]] = entry;
            }
            else {
                places[key] = int(all.size());
                all.append(entry);
            }
        }
    }
    return all;
}

QJsonArray lastOf(QJsonArray array, int max)
{
    while (array.size() > max) {
        array.removeFirst();
    }
    return array;
}

// A list for someone who has none yet: signed by exactly this key, since links would lead to any other
bool isFirstList(const QString& key, const Signed& list)
{
    try {
        return judgeList(key, {}, list.list, list.signature) == "accepted" && readList(list.list)["key"] == key;
    } catch (const Refusal&) {
        return false;
    }
}
}

Secret::~Secret()
{
    if (isDetached()) {
        OPENSSL_cleanse(data(), size_t(size()));
    }
}

QByteArray AccountFormat::randomBytes(int bytes)
{
    QByteArray result(bytes, Qt::Uninitialized);
    if (RAND_bytes(out(result), bytes) != 1) {
        qFatal("No random numbers");
    }
    return result;
}

QByteArray AccountFormat::raw(const QString& hex)
{
    return QByteArray::fromHex(hex.toLatin1());
}

QString AccountFormat::hex(const QByteArray& bytes)
{
    return QString::fromLatin1(bytes.toHex());
}

QByteArray AccountFormat::sha256(const QByteArray& bytes)
{
    QByteArray hash(32, Qt::Uninitialized);
    if (EVP_Digest(bytes.constData(), size_t(bytes.size()), out(hash), nullptr, EVP_sha256(), nullptr) != 1) {
        qFatal("SHA-256 failed");
    }
    return hash;
}

QByteArray AccountFormat::publicOf(KeyType type, const QByteArray& bytes)
{
    const Key key = privateKey(type, bytes);
    QByteArray result(32, Qt::Uninitialized);
    size_t length = 32;
    if (EVP_PKEY_get_raw_public_key(key.get(), out(result), &length) != 1) {
        qFatal("No public key");
    }
    return result;
}

QString AccountFormat::fingerprint(const QString& certificate)
{
    return hex(sha256(QByteArray::fromBase64(certificate.toLatin1())));
}

bool AccountFormat::verify(const QByteArray& key, const QByteArray& signature, const char* name, const QByteArray& bytes)
{
    const Key signer(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, in(key), size_t(key.size())));
    const DigestContext context(EVP_MD_CTX_new());
    const QByteArray message = label(name) + bytes;
    return signature.size() == 64 && signer && context &&
            EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, signer.get()) == 1 &&
            EVP_DigestVerify(context.get(), in(signature), 64, in(message), size_t(message.size())) == 1;
}

Secret AccountFormat::drawWords(bool portuguese)
{
    Secret drawn;
    drawn.reserve(64); // growing would leave copies behind
    const Secret numbers = randomBytes(10);
    for (int i = 0; i < 5; i++) {
        // 2048 divides 65536: every word is as likely
        drawn.append(i ? " " : "").append(words(portuguese)[(uchar(numbers[2 * i]) << 8 | uchar(numbers[2 * i + 1])) % 2048]);
    }
    return drawn;
}

Secret AccountFormat::normalizeWords(const QString& typed)
{
    Secret all, word;
    all.reserve(64);
    word.reserve(16);
    int count = 0;
    for (int i = 0; i <= typed.size(); i++) {
        const QChar c = i < typed.size() ? typed[i].toLower() : QChar(' ');
        if (c >= 'a' && c <= 'z' && word.size() < 16) {
            word.append(c.toLatin1());
        }
        else if (!c.isSpace() && c != '-' && c != ',') {
            refuse("bad_words");
        }
        else if (!word.isEmpty()) {
            if (++count > 5 || !isWord(word)) {
                refuse("bad_words");
            }
            all.append(all.isEmpty() ? "" : " ").append(word);
            word = Secret();
            word.reserve(16);
        }
    }
    return count == 5 ? all : throw Refusal { "bad_words" };
}

Secret AccountFormat::accountKey(const Secret& words, const Secret& seed)
{
    const Secret salt = label("account") + seed;
    Secret key(QByteArray(32, Qt::Uninitialized));
    // OpenSSL needs more than the 128 MiB as its limit
    if (EVP_PBE_scrypt(words.constData(), size_t(words.size()), in(salt), size_t(salt.size()), 1 << 17, 8, 1, 1 << 28, out(key), 32) != 1) {
        refuse("no_memory");
    }
    return key;
}

Secret AccountFormat::newJoinCode()
{
    Secret code = randomBytes(20);
    for (char& letter : code) {
        letter = ALPHABET[letter & 31];
    }
    return code;
}

Secret AccountFormat::normalizeCode(const QString& typed, int length)
{
    Secret code;
    code.reserve(length);
    for (const QChar given : typed) {
        const QChar c = given.toUpper();
        if (c.isSpace() || c == '-') {
            continue;
        }
        const char letter = c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c.toLatin1();
        if (!letter || !strchr(ALPHABET, letter) || code.size() == length) {
            refuse("bad_code");
        }
        code.append(letter);
    }
    return code.size() == length ? code : throw Refusal { "bad_code" };
}

QString AccountFormat::printed(const Secret& code)
{
    QString text;
    for (int i = 0; i < code.size(); i++) {
        text += (i && i % 4 == 0 ? "-" : "") + QString(QLatin1Char(code[i]));
    }
    return text;
}

QString AccountFormat::recoveryCode(const Secret& seed)
{
    const quint16 check = recoveryCodeCheck(seed);
    Secret bits;
    bits.reserve(18);
    bits.append(seed).append(char(check >> 4)).append(char(check << 4));
    Secret code(QByteArray(28, Qt::Uninitialized));
    for (int i = 0; i < 28; i++) {
        const int at = i * 5;
        const int two = uchar(bits[at / 8]) << 8 | (at / 8 + 1 < 18 ? uchar(bits[at / 8 + 1]) : 0);
        code[i] = ALPHABET[two >> (11 - at % 8) & 31];
    }
    return printed(code);
}

Secret AccountFormat::readRecoveryCode(const QString& typed)
{
    const Secret code = normalizeCode(typed, 28);
    Secret bits(QByteArray(18, '\0'));
    for (int i = 0; i < 140; i++) {
        const auto letter = strchr(ALPHABET, code[i / 5]) - ALPHABET;
        bits[i / 8] = char(bits[i / 8] | (letter >> (4 - i % 5) & 1) << (7 - i % 8));
    }
    const quint16 check = quint16((uchar(bits[16]) << 8 | uchar(bits[17])) >> 4);
    bits.resize(16);
    return check == recoveryCodeCheck(bits) ? bits : throw Refusal { "bad_code" };
}

QString AccountFormat::topicOf(const QByteArray& secret)
{
    return hex(sha256(Secret(label("topic") + secret)).left(16));
}

JoinKeys AccountFormat::joinKeys(const Secret& code)
{
    return { derive(code, "join-listen"), derive(code, "join-request"), derive(code, "join-answer") };
}

Secret AccountFormat::recoveryKey(const Secret& seed)
{
    return derive(seed, "recovery");
}

QString AccountFormat::recoveryCheck(const Secret& recoveryKey)
{
    return hex(sha256(Secret(label("recovery-check") + recoveryKey)));
}

RecoveryKeys AccountFormat::recoveryKeys(const Secret& recoveryKey)
{
    return { derive(recoveryKey, "recovery-listen"), derive(recoveryKey, "recovery-request") };
}

QByteArray AccountFormat::sealDevice(const Secret& from, const QByteArray& to, const QByteArray& text, const QByteArray& nonce)
{
    const QByteArray sender = publicOf(KeyType::Agree, from);
    const QByteArray head = '\1' + sender;
    return head + nonce + encrypt(derive(agree(from, to), "envelope", sender + to), nonce, head + to, text);
}

Opened AccountFormat::openDevice(const Secret& mine, const QByteArray& envelope)
{
    if (envelope.size() > MAX_ENVELOPE) {
        refuse("too_large");
    }
    if (envelope.size() < 1 + 32 + NONCE + TAG || envelope[0] != 1) {
        refuse("unreadable");
    }
    const QByteArray sender = envelope.mid(1, 32);
    const QByteArray receiver = publicOf(KeyType::Agree, mine);
    return { hex(sender), decrypt(derive(agree(mine, sender), "envelope", sender + receiver), envelope.mid(33, NONCE),
                                  envelope.left(33) + receiver, envelope.mid(45)) };
}

QByteArray AccountFormat::sealShared(Kind kind, const Secret& key, const QByteArray& text, const QByteArray& nonce)
{
    return char(kind) + nonce + encrypt(key, nonce, QByteArray(1, kind), text);
}

QByteArray AccountFormat::openShared(Kind kind, const Secret& key, const QByteArray& envelope)
{
    if (envelope.size() > MAX_ENVELOPE) {
        refuse("too_large");
    }
    if (envelope.size() < 1 + NONCE + TAG || envelope[0] != kind) {
        refuse("unreadable");
    }
    return decrypt(key, envelope.mid(1, NONCE), QByteArray(1, kind), envelope.mid(1 + NONCE));
}

QByteArray AccountFormat::sealSecret(const char* name, const Secret& secret, const QByteArray& to, const Secret& ephemeral)
{
    // The key is used once, so the nonce is constant
    const QByteArray sender = publicOf(KeyType::Agree, ephemeral);
    return sender + encrypt(derive(agree(ephemeral, to), name, sender + to), QByteArray(NONCE, '\0'), {}, secret);
}

Secret AccountFormat::openSecret(const char* name, const Secret& mine, const QByteArray& sealed)
{
    const QByteArray sender = sealed.left(32);
    const Secret key = derive(agree(mine, sender), name, sender + publicOf(KeyType::Agree, mine));
    return decrypt(key, QByteArray(NONCE, '\0'), {}, sealed.mid(32));
}

bool AccountFormat::isCertificate(const QString& certificate)
{
    const QByteArray der = QByteArray::fromBase64(certificate.toLatin1());
    const uchar* position = in(der);
    const std::unique_ptr<X509, Deleter<X509_free>> read(d2i_X509(nullptr, &position, long(der.size())));
    uchar* again = nullptr;
    const int length = read ? i2d_X509(read.get(), &again) : -1;
    const bool same = length == der.size() && !memcmp(again, der.constData(), size_t(length));
    OPENSSL_free(again);
    return same;
}

TunnelKeys AccountFormat::tunnelKeys(const Secret& mine, const QByteArray& theirs, const QByteArray& client, const QByteArray& host,
                                     const QByteArray& clientDevice, const QByteArray& hostDevice)
{
    const Secret secret = agree(mine, theirs);
    const QByteArray context = client + host + clientDevice + hostDevice;
    return { derive(secret, "tunnel-client", context), derive(secret, "tunnel-host", context) };
}

QJsonObject AccountFormat::parse(const QByteArray& bytes)
{
    const QJsonDocument document = QJsonDocument::fromJson(bytes);
    // Qt would skip a byte order mark
    if (!document.isObject() || bytes.startsWith("\xef\xbb\xbf") || !isPlain(document.object())) {
        refuse("malformed");
    }
    return document.object();
}

QByteArray AccountFormat::write(const QJsonObject& object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool AccountFormat::isHex(const QJsonValue& value, int bytes)
{
    const QString text = value.toString();
    return text.size() == bytes * 2 && std::all_of(text.begin(), text.end(), [](QChar c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::optional<QByteArray> AccountFormat::readBase64(const QJsonValue& value, int max)
{
    const QString text = value.toString();
    const auto decoded = QByteArray::fromBase64Encoding(text.toUtf8(), QByteArray::AbortOnBase64DecodingErrors);
    if (text.isEmpty() || !decoded || decoded.decoded.size() > max || QString::fromLatin1(decoded.decoded.toBase64()) != text) {
        return std::nullopt;
    }
    return decoded.decoded;
}

QString AccountFormat::fitName(const QString& name)
{
    QString fit;
    for (const char32_t c : name.toUcs4()) { // lone surrogates become U+FFFD
        const QString next = fit + QString::fromUcs4(&c, 1);
        if (next.toUtf8().size() > MAX_NAME) {
            break;
        }
        if (c > 0xffff || !isHidden(char16_t(c))) {
            fit = next;
        }
    }
    fit = fit.trimmed();
    return fit.isEmpty() ? "?" : fit;
}

QList<Address> AccountFormat::usableAddresses(const QJsonValue& addresses)
{
    static const QList<QPair<QHostAddress, int>> unusable {
        { QHostAddress("0.0.0.0"), 8 }, { QHostAddress("127.0.0.0"), 8 }, { QHostAddress("169.254.0.0"), 16 }, { QHostAddress("224.0.0.0"), 3 },
        { QHostAddress("::"), 96 }, { QHostAddress("::ffff:0:0"), 96 }, { QHostAddress("fe80::"), 10 }, { QHostAddress("ff00::"), 8 },
    };

    QList<Address> usable;
    for (const QJsonValue& entry : addresses.toArray()) {
        const QString text = entry["ip"].toString();
        const QHostAddress ip(text);
        // Qt also reads forms like 127.1 and 0x7f.0.0.1
        const bool literal = ip.protocol() == QAbstractSocket::IPv4Protocol ? ip.toString() == text
                                                                            : ip.protocol() == QAbstractSocket::IPv6Protocol && !text.contains('%');
        if (literal && isCount(entry["port"], 65535) && usable.size() < MAX_ADDRESSES &&
                std::none_of(unusable.begin(), unusable.end(), [&](const auto& range) {
                    return range.first.protocol() == ip.protocol() && ip.isInSubnet(range.first, range.second);
                })) {
            usable.append({ ip, quint16(entry["port"].toInt()) });
        }
    }
    return usable;
}

QJsonObject AccountFormat::readList(const QByteArray& bytes)
{
    if (bytes.size() > MAX_LIST) {
        refuse("too_large");
    }
    QJsonObject list = parse(bytes);
    if (list["format"].toInteger() > 1) {
        refuse("newer_format");
    }
    const QJsonArray devices = list["devices"].toArray();
    if (list["format"].toInteger() != 1 || !isCount(list["version"], MAX_VERSION) || !isHex(list["key"], 32) || !isHex(list["recovery_check"], 32) ||
            !allOf(list["devices"], MAX_DEVICES, [](const QJsonValue& device) { return isDevice(device); }) ||
            !allOf(list["removed"], MAX_REMOVED, [](const QJsonValue& entry) { return isHex(entry["key"], 32) && isHex(entry["certificate"], 32); }) ||
            !allOf(list["links"], MAX_LINKS, [](const QJsonValue& link) {
                return isHex(link["from"], 32) && isHex(link["to"], 32) && isHex(link["signature"], 64);
            }) ||
            !isUnique(devices, "key") || !isUnique(devices, "certificate") || !isUnique(devices, "topic")) {
        refuse("malformed");
    }

    const QSet<QString> removed = keysOf(list["removed"].toArray());
    QJsonArray left;
    for (const QJsonValue& device : devices) {
        if (!removed.contains(device["key"].toString())) {
            left.append(device);
        }
    }
    list["devices"] = left;
    return list;
}

QList<QJsonObject> AccountFormat::devicesOf(const QJsonObject& list, const char* kind)
{
    QList<QJsonObject> devices;
    for (const QJsonValue& device : list["devices"].toArray()) {
        if (!kind || device["kind"] == QLatin1String(kind)) {
            devices.append(device.toObject());
        }
    }
    return devices;
}

QJsonObject AccountFormat::deviceOf(const QJsonObject& list, const QString& key)
{
    for (const QJsonObject& device : devicesOf(list)) {
        if (device["key"] == key) {
            return device;
        }
    }
    return {};
}

std::optional<Signed> AccountFormat::readSigned(const QJsonObject& answer)
{
    const auto list = readBase64(answer["list"], MAX_LIST);
    return list && isHex(answer["signature"], 64) ? std::optional<Signed>({ *list, raw(answer["signature"].toString()) }) : std::nullopt;
}

Signed AccountFormat::signList(QJsonObject content, const Secret& key)
{
    content["format"] = 1;
    content["key"] = hex(publicOf(KeyType::Sign, key));
    const QByteArray bytes = write(content);
    (void)readList(bytes);
    return { bytes, sign(key, "list", bytes) };
}

QJsonObject AccountFormat::signLink(const Secret& from, const QByteArray& to)
{
    const QByteArray old = publicOf(KeyType::Sign, from);
    return { { "from", hex(old) }, { "to", hex(to) }, { "signature", hex(sign(from, "link", old + to)) } };
}

// Whether signed replacements lead from one key to the other
bool AccountFormat::leadsTo(const QJsonArray& links, const QString& from, const QString& to)
{
    QStringList reached { from };
    for (int i = 0; i < reached.size(); i++) {
        for (const QJsonValue& link : links) {
            const QString next = link["to"].toString();
            if (link["from"] == reached[i] && !reached.contains(next) &&
                    verify(raw(reached[i]), raw(link["signature"].toString()), "link", raw(reached[i]) + raw(next))) {
                reached.append(next);
            }
        }
    }
    return reached.contains(to);
}

QString AccountFormat::judgeList(const QString& key, const QByteArray& mine, const QByteArray& bytes, const QByteArray& signature)
{
    const QJsonObject list = readList(bytes);
    if (!verify(raw(list["key"].toString()), signature, "list", bytes)) {
        return "bad_signature";
    }
    if (!leadsTo(list["links"].toArray(), key, list["key"].toString())) {
        return "unknown_key";
    }
    if (mine.isEmpty()) {
        return "accepted";
    }
    const qint64 version = readList(mine)["version"].toInteger();
    if (list["version"].toInteger() != version) {
        return list["version"].toInteger() > version ? "accepted" : "older";
    }
    return bytes == mine ? "same" : "conflict";
}

Secret AccountFormat::mergeKey(const QString& key, const Secret& own, const Secret& device, const Secret& words, const Signed& theirs)
{
    const QJsonObject list = readList(theirs.list);
    const QString signer = list["key"].toString();
    if (!verify(raw(signer), theirs.signature, "list", theirs.list)) {
        return {};
    }
    if (signer == key) {
        return own;
    }
    const QJsonObject entry = deviceOf(list, hex(publicOf(KeyType::Agree, device)));
    if (entry["kind"] != "client") {
        return {};
    }
    try {
        const Secret made = accountKey(words, openSecret("seed", device, raw(entry["seed"].toString())));
        return hex(publicOf(KeyType::Sign, made)) == signer ? made : Secret();
    } catch (const Refusal&) {
        return {}; // a seed that doesn't open
    }
}

MergeAsks AccountFormat::mergeAsks(const QJsonObject& mine, const QJsonObject& theirs)
{
    const QSet<QString> gone = keysOf(mine["removed"].toArray());
    const QSet<QString> goneThere = keysOf(theirs["removed"].toArray());
    const QSet<QString> known = keysOf(mine["devices"].toArray()) + gone;
    MergeAsks asks;
    for (const QJsonObject& device : devicesOf(theirs)) {
        if (!known.contains(device["key"].toString())) {
            asks.added.append(device["key"].toString());
        }
    }
    for (const QJsonObject& device : devicesOf(mine)) {
        if (goneThere.contains(device["key"].toString())) {
            asks.removed.append(device["key"].toString());
        }
    }
    asks.nothing = asks.added.isEmpty() && gone.contains(goneThere) &&
            leadsTo(mine["links"].toArray(), theirs["key"].toString(), mine["key"].toString()) &&
            theirs["version"].toInteger() < mine["version"].toInteger();
    return asks;
}

Merged AccountFormat::mergeLists(const QJsonObject& mine, const QJsonObject& theirs, const QMap<QString, bool>& stays)
{
    const auto byKey = [](const QJsonValue& entry) { return entry["key"].toString(); };
    const MergeAsks asks = mergeAsks(mine, theirs);
    for (const QString& key : asks.added + asks.removed) {
        if (!stays.contains(key)) {
            refuse("undecided");
        }
    }

    const QSet<QString> gone = keysOf(mine["removed"].toArray());
    QJsonArray devices, left;
    QSet<QString> certificates;
    for (const QJsonValue& device : unite({ theirs["devices"].toArray(), mine["devices"].toArray() }, byKey)) { // for one key, our entry
        const QString certificate = device["certificate"].toString();
        if (!gone.contains(byKey(device)) && stays.value(byKey(device), true)) {
            devices.append(device);
            if (certificate.isEmpty()) {
                continue;
            }
            if (certificates.contains(certificate)) {
                refuse("undecided"); // one computer with two keys
            }
            certificates.insert(certificate);
        }
        else if (!certificate.isEmpty()) {
            left.append(QJsonObject { { "key", device["key"] }, { "certificate", fingerprint(certificate) } });
        }
    }

    const QSet<QString> kept = keysOf(devices);
    QJsonArray removed;
    for (const QJsonValue& entry : unite({ theirs["removed"].toArray(), mine["removed"].toArray(), left }, byKey)) {
        if (!kept.contains(byKey(entry))) {
            removed.append(entry);
        }
    }
    const qint64 version = qMax(mine["version"].toInteger(), theirs["version"].toInteger()) + 1;
    if (version > MAX_VERSION || theirs["version"].toInteger() - mine["version"].toInteger() > MAX_VERSION_STEP) {
        refuse("version_limit");
    }

    // Nobody who leaves may know the secrets of the key that signs. Our old key of a computer that joined again is no other device.
    const QSet<QString> ours = keysOf(mine["devices"].toArray());
    const auto safe = [&](const QJsonObject& list) {
        const auto all = devicesOf(list);
        return std::all_of(all.begin(), all.end(), [&](const QJsonObject& device) {
            return kept.contains(byKey(device)) || (ours.contains(byKey(device)) && certificates.contains(device["certificate"].toString()));
        });
    };
    const bool toMine = leadsTo(mine["links"].toArray(), byKey(theirs), byKey(mine));
    const bool toTheirs = leadsTo(theirs["links"].toArray(), byKey(mine), byKey(theirs));

    Merged merged { mine, toMine && safe(mine) && (!toTheirs || safe(theirs)) ? "mine" : toTheirs && !toMine && safe(theirs) ? "theirs" : "new" };
    merged.list["version"] = version;
    merged.list["devices"] = devices;
    merged.list["removed"] = lastOf(removed, MAX_REMOVED);
    merged.list["links"] = lastOf(unite({ theirs["links"].toArray(), mine["links"].toArray() }, [](const QJsonValue& link) {
        return link["from"].toString() + link["to"].toString();
    }), MAX_LINKS);
    return merged;
}

QJsonObject AccountFormat::readAnswer(const Secret& mine, const QString& host, const QString& id, const QByteArray& envelope)
{
    const Opened opened = openDevice(mine, envelope);
    if (opened.sender != host) {
        refuse("wrong_sender");
    }
    const QJsonObject answer = parse(opened.text);
    if (answer["reply_to"] != id || !answer["code"].isString()) {
        refuse("wrong_answer");
    }
    return answer;
}

QString AccountFormat::joinCommit(const QByteArray& nonce)
{
    return hex(sha256(label("join-commit") + nonce));
}

QString AccountFormat::joinCheck(const QByteArray& join, const QByteArray& waiting, const QByteArray& nonce)
{
    const QByteArray hash = sha256(label("join-check") + sha256(join) + sha256(waiting) + nonce);
    return QString::number(hash.left(4).toHex().toUInt(nullptr, 16) % 1000000).rightJustified(6, '0');
}

bool JoinShown::ended(qint64 now) const
{
    return over || now >= (approvedAt ? *approvedAt + APPROVED_SECONDS : JOIN_SECONDS);
}

JoinStep JoinShown::receive(qint64 now, const QByteArray& envelope)
{
    if (ended(now)) {
        return { "refused", {}, {} };
    }
    const QByteArray bytes = openShared(JOIN, joinKeys(code).request, envelope);
    const QJsonObject message = parse(bytes);
    if (message["type"] == "join" && isHex(message["id"], 16) && isHex(message["commit"], 32) && isJoiner(message["device"])) {
        if (join.isEmpty()) {
            join = bytes;
        }
        if (join == bytes) {
            return { "waiting", {}, {} };
        }
    }
    else if (message["type"] == "open" && isHex(message["nonce"], 32) && !join.isEmpty()) {
        const QJsonObject first = parse(join);
        const QByteArray nonce = raw(message["nonce"].toString());
        if (message["id"] == first["id"] && first["commit"] == joinCommit(nonce)) {
            return { approvedAt ? "joined" : "waiting", joinCheck(join, waiting, nonce), {} };
        }
    }
    over = true; // any surprise: the code is spent
    return { "refused", {}, {} };
}

JoinStep JoinTyped::receive(const QByteArray& envelope)
{
    const QJsonObject sent = parse(join);
    const QByteArray bytes = openShared(JOIN, joinKeys(code).answer, envelope);
    const QJsonObject answer = parse(bytes);
    if (answer["reply_to"] != sent["id"]) {
        refuse("wrong_answer");
    }
    if (over) {
        return { "ended", {}, {} };
    }
    if (answer["code"] == "waiting" && isHex(answer["nonce"], 32) && isHex(answer["account"], 32)) {
        if (waiting.isEmpty()) {
            waiting = bytes; // only the first: a second one could be made to give any number
        }
        if (waiting == bytes) {
            return { "waiting", joinCheck(join, waiting, nonce), {} };
        }
    }
    else if (answer["code"] == "joined" && !waiting.isEmpty()) {
        const auto list = readSigned(answer);
        if (list && isFirstList(parse(waiting)["account"].toString(), *list)) {
            const QJsonObject read = readList(list->list);
            const QJsonObject asked = sent["device"].toObject();
            const QJsonObject entry = deviceOf(read, asked["key"].toString());
            try {
                if (!entry.isEmpty() && entry["kind"] == asked["kind"] && entry["certificate"] == asked["certificate"] && entry["topic"] == asked["topic"] &&
                        recoveryCheck(recoveryOf(entry, device)) == read["recovery_check"].toString()) {
                    return { "accepted", {}, *list };
                }
            } catch (const Refusal&) {
                // a secret that doesn't open
            }
        }
    }
    over = true;
    return { "ended", {}, {} };
}

Secret AccountFormat::recoveryOf(const QJsonObject& entry, const Secret& device)
{
    return entry["kind"] == "host" ? openSecret("host-recovery", device, raw(entry["recovery"].toString()))
                                   : recoveryKey(openSecret("seed", device, raw(entry["seed"].toString())));
}

QJsonObject AccountFormat::recoveryRequest(const Secret& accountKey, const QByteArray& device)
{
    const QByteArray id = randomBytes(16);
    return { { "type", "recover" }, { "id", hex(id) }, { "key", hex(device) }, { "signature", hex(sign(accountKey, "recover", id + device)) } };
}

JoinStep AccountFormat::recoveryAnswer(const Secret& mine, const QString& key, const QString& id, const QByteArray& envelope)
{
    const Opened opened = openDevice(mine, envelope);
    const QJsonObject answer = parse(opened.text);
    if (answer["reply_to"] != id || (answer["code"] != "recovered" && answer["code"] != "wrong_words")) {
        refuse("wrong_answer");
    }
    if (answer["code"] != "recovered") {
        return { "wrong_words", {}, {} };
    }
    const auto list = readSigned(answer);
    if (!list) {
        refuse("malformed");
    }
    if (!isFirstList(key, *list)) {
        refuse("bad_signature");
    }
    if (deviceOf(readList(list->list), opened.sender)["kind"] != "host") {
        refuse("wrong_sender");
    }
    return { "recovered", {}, *list };
}

Secret AccountFormat::readInvite(const QString& code)
{
    const auto decoded = QByteArray::fromBase64Encoding(code.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (code.size() != 44 || !decoded || decoded.decoded.size() != 33) {
        refuse("bad_code");
    }
    if (decoded.decoded[0] != 1) {
        refuse("unknown_version");
    }
    return decoded.decoded;
}

InviteKeys AccountFormat::inviteKeys(const Secret& code)
{
    return { hex(code.mid(1, 16)), derive(code, "invite-request"), derive(code, "invite-answer") };
}

QByteArray AccountFormat::openInvite(const Secret& key, const QByteArray& envelope)
{
    if (envelope.size() > MAX_INVITE_ENVELOPE) {
        refuse("too_large");
    }
    return openShared(INVITE, key, envelope);
}

QString AccountFormat::inviteCommit(const QByteArray& nonce)
{
    return hex(sha256(label("invite-commit") + nonce));
}

QString AccountFormat::inviteHost(const QByteArray& salt, const QByteArray& certificate)
{
    return hex(sha256(label("invite-host") + salt + certificate));
}

QString AccountFormat::inviteCheck(const QByteArray& ask, const QByteArray& waiting, const QByteArray& nonce)
{
    const QByteArray hash = sha256(label("invite-check") + sha256(ask) + sha256(waiting) + nonce);
    return QString::number(hash.left(4).toHex().toUInt(nullptr, 16) % 10000).rightJustified(4, '0');
}

InviteStep InviteAsked::receive(const QByteArray& envelope)
{
    const QByteArray bytes = openInvite(inviteKeys(code).answer, envelope);
    const QJsonObject answer = parse(bytes);
    if (answer["reply_to"] != parse(ask)["id"]) {
        refuse("wrong_answer");
    }
    if (over) {
        return { "ended" };
    }
    if (answer["code"] == "waiting" && isHex(answer["nonce"], 32) && isHex(answer["host"], 32)) {
        if (waiting.isEmpty()) {
            waiting = bytes; // only the first: a second one could be made to give any number
        }
        if (waiting == bytes) {
            return { "waiting", inviteCheck(ask, waiting, nonce) };
        }
    }
    over = true;
    if (answer["code"] == "refused" || answer["code"] == "busy") {
        return { answer["code"].toString() };
    }
    if (answer["code"] == "approved" && !waiting.isEmpty() && isName(answer["name"]) && isHex(answer["salt"], 32)) {
        const auto certificate = readBase64(answer["certificate"], MAX_CERTIFICATE);
        if (certificate && isCertificate(answer["certificate"].toString()) &&
                inviteHost(raw(answer["salt"].toString()), *certificate) == parse(waiting)["host"].toString()) {
            return { "approved", {}, answer["name"].toString(), answer["certificate"].toString(), answer["network"].toString(),
                     usableAddresses(answer["addresses"]) };
        }
    }
    return { "ended" };
}
