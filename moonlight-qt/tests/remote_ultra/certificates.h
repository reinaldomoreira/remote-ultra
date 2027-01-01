#pragma once

// Certificates of hosts that exist only in a test

#include <QSslCertificate>
#include <QSslKey>

#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509v3.h>

#include <memory>
#include <utility>

using KeyPair = std::shared_ptr<EVP_PKEY>;

inline KeyPair newKeyPair()
{
    return KeyPair(EVP_RSA_gen(2048), EVP_PKEY_free);
}

// Self-signed without an issuer. The dates are fixed: macOS limits how long certificates newer than July 2019 last.
inline QSslCertificate certificate(const KeyPair& keys, int serial, const char* name = "IP:127.0.0.1", const KeyPair& issuer = {})
{
    const std::unique_ptr<X509, decltype(&X509_free)> cert(X509_new(), X509_free);
    X509_set_version(cert.get(), 2);
    ASN1_INTEGER_set(X509_get_serialNumber(cert.get()), serial);
    ASN1_TIME_set_string_X509(X509_getm_notBefore(cert.get()), "20190601000000Z");
    ASN1_TIME_set_string_X509(X509_getm_notAfter(cert.get()), "20991231000000Z");
    X509_set_pubkey(cert.get(), keys.get());

    const std::unique_ptr<X509_NAME, decltype(&X509_NAME_free)> subject(X509_NAME_new(), X509_NAME_free);
    X509_NAME_add_entry_by_txt(subject.get(), "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("host"), -1, -1, 0);
    X509_set_subject_name(cert.get(), subject.get());
    if (issuer) {
        const std::unique_ptr<X509_NAME, decltype(&X509_NAME_free)> authority(X509_NAME_new(), X509_NAME_free);
        X509_NAME_add_entry_by_txt(authority.get(), "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("authority"), -1, -1, 0);
        X509_set_issuer_name(cert.get(), authority.get());
    }
    else {
        X509_set_issuer_name(cert.get(), subject.get());
    }

    for (const auto& [nid, value] : { std::pair(NID_subject_alt_name, name), std::pair(NID_ext_key_usage, "serverAuth") }) {
        X509_EXTENSION* extension = X509V3_EXT_conf_nid(nullptr, nullptr, nid, value);
        X509_add_ext(cert.get(), extension, -1);
        X509_EXTENSION_free(extension);
    }
    X509_sign(cert.get(), issuer ? issuer.get() : keys.get(), EVP_sha256());

    QByteArray der(i2d_X509(cert.get(), nullptr), Qt::Uninitialized);
    auto out = reinterpret_cast<unsigned char*>(der.data());
    i2d_X509(cert.get(), &out);
    return QSslCertificate(der, QSsl::Der);
}

inline QSslKey privateKey(const KeyPair& keys)
{
    QByteArray der(i2d_PrivateKey(keys.get(), nullptr), Qt::Uninitialized);
    auto out = reinterpret_cast<unsigned char*>(der.data());
    i2d_PrivateKey(keys.get(), &out);
    return QSslKey(der, QSsl::Rsa, QSsl::Der);
}
