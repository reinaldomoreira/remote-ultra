package com.limelight.remote_ultra;

import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.security.SecureRandom;
import java.util.Arrays;

import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/** The algorithms of docs/account-format.md, section 1. The native ones are in jni/remote_ultra/account_crypto.c. */
final class AccountCrypto {
    static {
        System.loadLibrary("moonlight-core");
    }

    static final int TAG = 16;
    static final int NONCE = 12;

    private static final SecureRandom RANDOM = new SecureRandom();

    private AccountCrypto() {}

    /** Null if there is not enough memory. */
    static native byte[] scrypt(byte[] words, byte[] salt);

    /** signs: an Ed25519 key, otherwise X25519. */
    static native byte[] publicKey(boolean signs, byte[] privateKey);

    /** X25519. Null for a key of low order. */
    static native byte[] agree(byte[] mine, byte[] theirs);

    static native byte[] sign(byte[] privateKey, byte[] message);

    static native boolean verify(byte[] publicKey, byte[] signature, byte[] message);

    /** Whether it parses and encoding it again gives the same bytes. */
    static native boolean isCertificate(byte[] der);

    static byte[] random(int bytes) {
        byte[] result = new byte[bytes];
        RANDOM.nextBytes(result);
        return result;
    }

    static byte[] join(byte[]... parts) {
        ByteArrayOutputStream all = new ByteArrayOutputStream();
        for (byte[] part : parts) {
            all.write(part, 0, part.length);
        }
        return all.toByteArray();
    }

    static byte[] label(String name) {
        return ("remote-ultra-" + name + "-v1\0").getBytes(StandardCharsets.US_ASCII);
    }

    static byte[] sha256(byte[] bytes) {
        try {
            return MessageDigest.getInstance("SHA-256").digest(bytes);
        } catch (NoSuchAlgorithmException e) {
            throw new RuntimeException(e);
        }
    }

    /** HKDF-SHA256 with an empty salt and one block of output. */
    static byte[] derive(byte[] secret, String name, byte[]... context) {
        byte[] extracted = hmac(new byte[32], secret);
        try {
            return hmac(extracted, join(label(name), join(context), new byte[] {1}));
        } finally {
            erase(extracted);
        }
    }

    private static byte[] hmac(byte[] key, byte[] bytes) {
        try {
            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(new SecretKeySpec(key, "HmacSHA256"));
            return mac.doFinal(bytes);
        } catch (GeneralSecurityException e) {
            throw new RuntimeException(e);
        }
    }

    /** AES-256-GCM, with the tag at the end. */
    static byte[] encrypt(byte[] key, byte[] nonce, byte[] extra, byte[] text) {
        try {
            return aes(Cipher.ENCRYPT_MODE, key, nonce, extra, text);
        } catch (GeneralSecurityException e) {
            throw new RuntimeException(e);
        }
    }

    /** Null if it doesn't open. */
    static byte[] decrypt(byte[] key, byte[] nonce, byte[] extra, byte[] sealed) {
        if (sealed.length < TAG) {
            return null;
        }
        try {
            return aes(Cipher.DECRYPT_MODE, key, nonce, extra, sealed);
        } catch (GeneralSecurityException e) {
            return null;
        }
    }

    private static byte[] aes(int mode, byte[] key, byte[] nonce, byte[] extra, byte[] input) throws GeneralSecurityException {
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(mode, new SecretKeySpec(key, "AES"), new GCMParameterSpec(8 * TAG, nonce));
        cipher.updateAAD(extra);
        return cipher.doFinal(input);
    }

    /** Java may have moved it before and left a copy, so this is only the best it can do. */
    static void erase(byte[] secret) {
        if (secret != null) {
            Arrays.fill(secret, (byte) 0);
        }
    }
}
