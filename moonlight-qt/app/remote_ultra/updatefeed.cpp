#include "updatefeed.h"
#include "brand.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QVersionNumber>
#include <QtDebug>

#include <openssl/evp.h>

#include <algorithm>
#include <memory>

#define FEED_FORMAT 1
#define MAX_INSTALLER_SIZE (qint64(1) << 30)

static bool isSignedWith(const QByteArray& key, const QByteArray& data, const QByteArray& signature)
{
    const auto bytes = [](const QByteArray& array) { return reinterpret_cast<const unsigned char*>(array.constData()); };
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> publicKey(
                EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, bytes(key), size_t(key.size())), EVP_PKEY_free);
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    return publicKey && context &&
            EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, publicKey.get()) == 1 &&
            EVP_DigestVerify(context.get(), bytes(signature), size_t(signature.size()), bytes(data), size_t(data.size())) == 1;
}

std::optional<Update> UpdateFeed::read(const QByteArray& feed, const QByteArray& signature, const QList<QByteArray>& keys,
                                       const QString& homepage, const QString& currentVersion)
{
    // Before anything in it is looked at
    if (std::none_of(keys.begin(), keys.end(), [&](const QByteArray& key) { return isSignedWith(key, feed, signature); })) {
        qWarning() << "The update feed is not signed with our key";
        return std::nullopt;
    }

    const QJsonObject values = QJsonDocument::fromJson(feed).object();
    if (values["format"].toInt() != FEED_FORMAT || values["product"].toString() != Brand::value("id") ||
            values["system"].toString() != SYSTEM) {
        qWarning() << "The update feed is not for this program";
        return std::nullopt;
    }

    static const QRegularExpression version("\\A\\d{1,5}\\.\\d{1,5}\\.\\d{1,5}\\z");
    static const QRegularExpression sha256("\\A[0-9a-f]{64}\\z");
    static const QRegularExpression name("\\A[A-Za-z0-9][A-Za-z0-9._-]{0,99}\\.(msi|dmg)\\z"); // the download gets it
    const Update update {
        values["version"].toString(),
        QUrl(values["url"].toString(), QUrl::StrictMode).adjusted(QUrl::NormalizePathSegments),
        values["size"].toInteger(),
        QByteArray::fromHex(values["sha256"].toString().toLatin1()),
    };
    // The home page is an https address, so this one is too
    if (!version.match(update.version).hasMatch() || !sha256.match(values["sha256"].toString()).hasMatch() ||
            !update.url.isValid() || !update.url.toString().startsWith(homepage + '/') ||
            !name.match(update.url.fileName(QUrl::PrettyDecoded)).hasMatch() || // with %2F as it is, not as the end of a folder
            update.size <= 0 || update.size > MAX_INSTALLER_SIZE) {
        qWarning() << "The update feed is not valid";
        return std::nullopt;
    }
    if (QVersionNumber::fromString(update.version) <= QVersionNumber::fromString(currentVersion)) {
        return std::nullopt;
    }
    return update;
}

bool Update::matches(const QString& path) const
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return file.open(QIODevice::ReadOnly) && file.size() == size && hash.addData(&file) && hash.result() == sha256;
}
