// What Java lacks on some Android versions that the app supports and the optional account needs (docs/account-format.md,
// sections 1 and 2), from the OpenSSL that the app already links. NULL or false for whatever is refused.
#include <jni.h>

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/x509.h>

#include <string.h>

#define KEY 32
#define SIGNATURE 64
#define MAX_SECRET 128 // five words, or a label and a seed

#define NATIVE(type, name) JNIEXPORT type JNICALL Java_com_limelight_remote_1ultra_AccountCrypto_##name

static int take(JNIEnv* env, jbyteArray from, unsigned char* to, jsize size) {
    if (from == NULL || (*env)->GetArrayLength(env, from) != size) {
        return 0;
    }
    (*env)->GetByteArrayRegion(env, from, 0, size, (jbyte*)to);
    return 1;
}

static jbyteArray give(JNIEnv* env, const unsigned char* bytes, jsize size) {
    jbyteArray array = (*env)->NewByteArray(env, size);
    if (array != NULL) {
        (*env)->SetByteArrayRegion(env, array, 0, size, (const jbyte*)bytes);
    }
    return array;
}

NATIVE(jbyteArray, scrypt)(JNIEnv* env, jclass clazz, jbyteArray words, jbyteArray salt) {
    unsigned char wordBytes[MAX_SECRET], saltBytes[MAX_SECRET], key[KEY];
    const jsize wordsSize = (*env)->GetArrayLength(env, words), saltSize = (*env)->GetArrayLength(env, salt);
    jbyteArray result = NULL;
    // OpenSSL needs more than the 128 MiB as its limit
    if (wordsSize <= MAX_SECRET && saltSize <= MAX_SECRET && take(env, words, wordBytes, wordsSize) && take(env, salt, saltBytes, saltSize) &&
            EVP_PBE_scrypt((const char*)wordBytes, wordsSize, saltBytes, saltSize, 1 << 17, 8, 1, 1 << 28, key, KEY) == 1) {
        result = give(env, key, KEY);
    }
    OPENSSL_cleanse(wordBytes, sizeof(wordBytes));
    OPENSSL_cleanse(saltBytes, sizeof(saltBytes));
    OPENSSL_cleanse(key, sizeof(key));
    ERR_clear_error();
    return result;
}

static EVP_PKEY* privateKey(JNIEnv* env, int type, jbyteArray bytes) {
    unsigned char raw[KEY];
    EVP_PKEY* key = take(env, bytes, raw, KEY) ? EVP_PKEY_new_raw_private_key(type, NULL, raw, KEY) : NULL;
    OPENSSL_cleanse(raw, sizeof(raw));
    return key;
}

static EVP_PKEY* publicKey(JNIEnv* env, int type, jbyteArray bytes) {
    unsigned char raw[KEY];
    return take(env, bytes, raw, KEY) ? EVP_PKEY_new_raw_public_key(type, NULL, raw, KEY) : NULL;
}

NATIVE(jbyteArray, publicKey)(JNIEnv* env, jclass clazz, jboolean signs, jbyteArray privateBytes) {
    unsigned char raw[KEY];
    size_t size = KEY;
    EVP_PKEY* key = privateKey(env, signs ? EVP_PKEY_ED25519 : EVP_PKEY_X25519, privateBytes);
    jbyteArray result = key != NULL && EVP_PKEY_get_raw_public_key(key, raw, &size) == 1 ? give(env, raw, KEY) : NULL;
    EVP_PKEY_free(key);
    ERR_clear_error();
    return result;
}

// Fails for a key of low order, which would give everybody the same secret
NATIVE(jbyteArray, agree)(JNIEnv* env, jclass clazz, jbyteArray mine, jbyteArray theirs) {
    unsigned char secret[KEY];
    size_t size = KEY;
    EVP_PKEY* own = privateKey(env, EVP_PKEY_X25519, mine);
    EVP_PKEY* other = publicKey(env, EVP_PKEY_X25519, theirs);
    EVP_PKEY_CTX* context = own != NULL && other != NULL ? EVP_PKEY_CTX_new(own, NULL) : NULL;
    jbyteArray result = NULL;
    if (context != NULL && EVP_PKEY_derive_init(context) == 1 && EVP_PKEY_derive_set_peer(context, other) == 1 &&
            EVP_PKEY_derive(context, secret, &size) == 1 && size == KEY) {
        result = give(env, secret, KEY);
    }
    EVP_PKEY_CTX_free(context);
    EVP_PKEY_free(own);
    EVP_PKEY_free(other);
    OPENSSL_cleanse(secret, sizeof(secret));
    ERR_clear_error();
    return result;
}

NATIVE(jbyteArray, sign)(JNIEnv* env, jclass clazz, jbyteArray privateBytes, jbyteArray message) {
    unsigned char signature[SIGNATURE];
    size_t size = SIGNATURE;
    jbyteArray result = NULL;
    EVP_PKEY* key = privateKey(env, EVP_PKEY_ED25519, privateBytes);
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    jbyte* bytes = (*env)->GetByteArrayElements(env, message, NULL);
    if (key != NULL && context != NULL && bytes != NULL && EVP_DigestSignInit(context, NULL, NULL, NULL, key) == 1 &&
            EVP_DigestSign(context, signature, &size, (const unsigned char*)bytes, (*env)->GetArrayLength(env, message)) == 1) {
        result = give(env, signature, SIGNATURE);
    }
    if (bytes != NULL) {
        (*env)->ReleaseByteArrayElements(env, message, bytes, JNI_ABORT);
    }
    EVP_MD_CTX_free(context);
    EVP_PKEY_free(key);
    ERR_clear_error();
    return result;
}

NATIVE(jboolean, verify)(JNIEnv* env, jclass clazz, jbyteArray publicBytes, jbyteArray signature, jbyteArray message) {
    unsigned char raw[SIGNATURE];
    if (!take(env, signature, raw, SIGNATURE)) {
        return JNI_FALSE;
    }
    EVP_PKEY* key = publicKey(env, EVP_PKEY_ED25519, publicBytes);
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    jbyte* bytes = (*env)->GetByteArrayElements(env, message, NULL);
    const int right = key != NULL && context != NULL && bytes != NULL && EVP_DigestVerifyInit(context, NULL, NULL, NULL, key) == 1 &&
            EVP_DigestVerify(context, raw, SIGNATURE, (const unsigned char*)bytes, (*env)->GetArrayLength(env, message)) == 1;
    if (bytes != NULL) {
        (*env)->ReleaseByteArrayElements(env, message, bytes, JNI_ABORT);
    }
    EVP_MD_CTX_free(context);
    EVP_PKEY_free(key);
    ERR_clear_error();
    return right ? JNI_TRUE : JNI_FALSE;
}

// Whether it parses, and encoding it again gives the same bytes. Here because the other programs ask OpenSSL too
NATIVE(jboolean, isCertificate)(JNIEnv* env, jclass clazz, jbyteArray der) {
    const jsize size = (*env)->GetArrayLength(env, der);
    jbyte* bytes = (*env)->GetByteArrayElements(env, der, NULL);
    if (bytes == NULL) {
        return JNI_FALSE;
    }
    const unsigned char* position = (const unsigned char*)bytes;
    unsigned char* again = NULL;
    X509* certificate = d2i_X509(NULL, &position, size);
    const int length = certificate != NULL ? i2d_X509(certificate, &again) : -1;
    const int same = length > 0 && length == size && memcmp(again, bytes, size) == 0;
    OPENSSL_free(again);
    X509_free(certificate);
    (*env)->ReleaseByteArrayElements(env, der, bytes, JNI_ABORT);
    ERR_clear_error();
    return same ? JNI_TRUE : JNI_FALSE;
}
