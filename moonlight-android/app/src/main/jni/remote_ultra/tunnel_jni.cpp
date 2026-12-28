// The tunnel of docs/account-format.md, section 11, for remote_ultra/Tunnel.java, which calls all of this on one thread.
#include <jni.h>

#include <openssl/crypto.h>

#include "tunnel.h"

#define NATIVE(type, name) extern "C" JNIEXPORT type JNICALL Java_com_limelight_remote_1ultra_Tunnel_00024Library_##name

namespace {
    tunnel::Tunnel* from(jlong handle) {
        return reinterpret_cast<tunnel::Tunnel*>(handle);
    }

    std::string take(JNIEnv* env, jobjectArray texts, jsize index) {
        auto text = static_cast<jstring>(env->GetObjectArrayElement(texts, index));
        std::string result;
        if (const char* characters = env->GetStringUTFChars(text, nullptr)) {
            result = characters;
            env->ReleaseStringUTFChars(text, characters);
        }
        env->DeleteLocalRef(text);
        return result;
    }

    void take(JNIEnv* env, jbyteArray bytes, tunnel::Key& key) {
        env->GetByteArrayRegion(bytes, 0, key.size(), reinterpret_cast<jbyte*>(key.data()));
    }

    std::vector<tunnel::Address> take(JNIEnv* env, jobjectArray ips, jintArray ports) {
        std::vector<tunnel::Address> addresses;
        for (jsize i = 0; i < env->GetArrayLength(ips); i++) {
            jint port = 0;
            env->GetIntArrayRegion(ports, i, 1, &port);
            addresses.push_back({take(env, ips, i), static_cast<std::uint16_t>(port)});
        }
        return addresses;
    }
}

NATIVE(jlong, create)(JNIEnv* env, jobject, jobjectArray stunIps, jintArray stunPorts, jboolean test) {
    tunnel::Config config;
    config.stun = take(env, stunIps, stunPorts);
    config.test = test == JNI_TRUE;
    return reinterpret_cast<jlong>(tunnel::Tunnel::create(std::move(config)).release());
}

NATIVE(jobjectArray, candidates)(JNIEnv* env, jobject, jlong handle) {
    const auto candidates = from(handle)->candidates();
    jobjectArray result = env->NewObjectArray(candidates.size(), env->FindClass("java/lang/String"), nullptr);
    for (std::size_t i = 0; result != nullptr && i < candidates.size(); i++) {
        jstring text = env->NewStringUTF((candidates[i].ip + " " + std::to_string(candidates[i].port)).c_str());
        if (text == nullptr) {
            return nullptr; // with an OutOfMemoryError
        }
        env->SetObjectArrayElement(result, i, text);
        env->DeleteLocalRef(text);
    }
    return result;
}

NATIVE(jintArray, ports)(JNIEnv* env, jobject, jlong handle) {
    const auto ports = from(handle)->ports();
    const std::vector<jint> values(ports.begin(), ports.end());
    jintArray result = env->NewIntArray(values.size());
    if (result != nullptr) {
        env->SetIntArrayRegion(result, 0, values.size(), values.data());
    }
    return result;
}

NATIVE(void, start)(JNIEnv* env, jobject, jlong handle, jbyteArray send, jbyteArray receive, jobjectArray peerIps, jintArray peerPorts) {
    tunnel::Key sendKey {}, receiveKey {};
    take(env, send, sendKey);
    take(env, receive, receiveKey);
    from(handle)->start(sendKey, receiveKey, take(env, peerIps, peerPorts));
    OPENSSL_cleanse(sendKey.data(), sendKey.size());
    OPENSSL_cleanse(receiveKey.data(), receiveKey.size());
}

NATIVE(jint, state)(JNIEnv*, jobject, jlong handle) {
    const auto state = from(handle)->state(); // first: the end is known once it has ended
    return static_cast<jint>(state) | static_cast<jint>(from(handle)->end()) << 8;
}

NATIVE(void, close)(JNIEnv*, jobject, jlong handle) {
    delete from(handle);
}
