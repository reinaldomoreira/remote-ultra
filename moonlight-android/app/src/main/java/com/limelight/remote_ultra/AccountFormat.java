package com.limelight.remote_ultra;

import com.limelight.BuildConfig;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.InetAddress;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Set;
import java.util.function.Function;
import java.util.function.Predicate;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import okhttp3.HttpUrl;
import okio.ByteString;

/**
 * The bytes of docs/account-format.md, which says why. No network, file or clock here. moonlight-qt/app/remote_ultra/accountformat.cpp
 * has the same names, and tooling/account-vectors the cases that both must pass.
 * Keys are 32 raw bytes in an array and lowercase hex in a String. A code is empty if there is nothing to say.
 */
final class AccountFormat {
    static final int MAX_ENVELOPE = 196608;
    static final int MAX_INVITE_ENVELOPE = 8192;
    static final int MAX_INVITE_LINK = 2048; // characters: any website can send one
    static final int MAX_LIST = 131072;
    static final int MAX_CERTIFICATE = 2048;
    static final int MAX_NAME = 64;
    static final int MAX_DEVICES = 32;
    static final int MAX_REMOVED = 64;
    static final int MAX_LINKS = 32;
    static final int MAX_ADDRESSES = 16;
    static final long MAX_VERSION = 2147483647;
    static final long MAX_VERSION_STEP = 1 << 20; // of a list to merge above ours, so that nobody uses the versions up
    static final int JOIN_SECONDS = 600;
    static final int APPROVED_SECONDS = 120;

    /** How envelopes between more than two devices start. */
    static final byte JOIN = 2;
    static final byte RECOVERY = 3;
    static final byte INVITE = 4;

    private static final String ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

    private AccountFormat() {}

    /** Thrown for what the format refuses, with the code that the document gives it. */
    static final class Refusal extends RuntimeException {
        final String code;

        Refusal(String code) {
            super(code);
            this.code = code;
        }
    }

    record Opened(String sender, byte[] text) {}

    record Address(String ip, int port) {}

    record Signed(byte[] list, byte[] signature) {}

    record JoinKeys(byte[] listen, byte[] request, byte[] answer) {
        void erase() {
            AccountCrypto.erase(listen);
            AccountCrypto.erase(request);
            AccountCrypto.erase(answer);
        }
    }

    record RecoveryKeys(byte[] listen, byte[] request) {}

    /** topic: where the computer listens. */
    record InviteKeys(String topic, byte[] request, byte[] answer) {}

    /** check: the four digits. answer: null unless it is an approval, whose name and certificate have been checked. */
    record InviteStep(String code, String check, Json answer) {
        InviteStep(String code) {
            this(code, "", null);
        }
    }

    /** nothing: the other list is only behind, so ours is sent as it is. */
    record MergeAsks(List<String> added, List<String> removed, boolean nothing) {}

    /** list: ours with the changes; the caller seals and signs it. signer: whose key signs, "mine", "theirs" or "new". */
    record Merged(Json list, String signer) {}

    /** check: the six digits. list: null unless the code brings one. */
    record JoinStep(String code, String check, Signed list) {
        JoinStep(String code) {
            this(code, "", null);
        }
    }

    static byte[] raw(String hex) {
        try {
            return ByteString.decodeHex(hex).toByteArray();
        } catch (IllegalArgumentException e) {
            throw new Refusal("malformed");
        }
    }

    static String hex(byte[] bytes) {
        return ByteString.of(bytes).hex();
    }

    static String base64(byte[] bytes) {
        return ByteString.of(bytes).base64();
    }

    private static byte[] ascii(String text) {
        return text.getBytes(StandardCharsets.US_ASCII);
    }

    private static byte[] sha256(byte[]... parts) {
        return AccountCrypto.sha256(AccountCrypto.join(parts));
    }

    private static byte[] orUnreadable(byte[] bytes) {
        if (bytes == null) {
            throw new Refusal("unreadable");
        }
        return bytes;
    }

    /** The public half of a device's key. */
    static byte[] publicOf(byte[] device) {
        return orUnreadable(AccountCrypto.publicKey(false, device));
    }

    /** The public half of an account's key. */
    static byte[] signerOf(byte[] accountKey) {
        return orUnreadable(AccountCrypto.publicKey(true, accountKey));
    }

    private static byte[] agree(byte[] mine, byte[] theirs, String name, byte[] sender, byte[] receiver) {
        byte[] shared = orUnreadable(AccountCrypto.agree(mine, theirs));
        try {
            return AccountCrypto.derive(shared, name, sender, receiver);
        } finally {
            AccountCrypto.erase(shared);
        }
    }

    private static byte[] sign(byte[] key, String name, byte[]... parts) {
        return orUnreadable(AccountCrypto.sign(key, AccountCrypto.join(AccountCrypto.label(name), AccountCrypto.join(parts))));
    }

    static boolean verify(byte[] key, byte[] signature, String name, byte[]... parts) {
        return AccountCrypto.verify(key, signature, AccountCrypto.join(AccountCrypto.label(name), AccountCrypto.join(parts)));
    }

    /** The SHA-256 of a certificate in base64, as hex. */
    static String fingerprint(String certificate) {
        ByteString der = ByteString.decodeBase64(certificate);
        return hex(sha256(der == null ? new byte[0] : der.toByteArray()));
    }

    // Words and codes

    /** English and Portuguese: no word is in both. */
    private static final class Words {
        static final List<String> ENGLISH = read("account-words.txt");
        static final List<String> PORTUGUESE = read("account-words-pt.txt");
        static final Set<String> ALL = new HashSet<>(ENGLISH);

        static {
            ALL.addAll(PORTUGUESE);
        }

        private static List<String> read(String name) {
            ByteArrayOutputStream text = new ByteArrayOutputStream();
            try (InputStream file = Objects.requireNonNull(AccountFormat.class.getResourceAsStream("/remote_ultra/" + name))) {
                byte[] part = new byte[8192];
                for (int size; (size = file.read(part)) >= 0; ) {
                    text.write(part, 0, size);
                }
            } catch (IOException e) {
                throw new RuntimeException(e);
            }
            List<String> words = Arrays.asList(new String(text.toByteArray(), StandardCharsets.US_ASCII).trim().split("\\s+"));
            if (words.size() != 2048) {
                throw new IllegalStateException(name + " is not complete");
            }
            return words;
        }
    }

    static byte[] drawWords(boolean portuguese) {
        List<String> words = portuguese ? Words.PORTUGUESE : Words.ENGLISH;
        byte[] numbers = AccountCrypto.random(10);
        List<String> drawn = new ArrayList<>();
        for (int i = 0; i < 10; i += 2) {
            drawn.add(words.get(((numbers[i] & 0xff) << 8 | numbers[i + 1] & 0xff) % 2048)); // 2048 divides 65536: every word is as likely
        }
        return ascii(String.join(" ", drawn));
    }

    static byte[] normalizeWords(String typed) {
        List<String> all = new ArrayList<>();
        StringBuilder word = new StringBuilder();
        for (int i = 0; i <= typed.length(); i++) {
            char c = i < typed.length() ? Character.toLowerCase(typed.charAt(i)) : ' ';
            if (c >= 'a' && c <= 'z' && word.length() < 16) {
                word.append(c);
            }
            else if (!isSpace(c) && c != '-' && c != ',') {
                throw new Refusal("bad_words");
            }
            else if (word.length() > 0) {
                if (all.size() == 5 || !Words.ALL.contains(word.toString())) {
                    throw new Refusal("bad_words");
                }
                all.add(word.toString());
                word.setLength(0);
            }
        }
        if (all.size() != 5) {
            throw new Refusal("bad_words");
        }
        return ascii(String.join(" ", all));
    }

    private static boolean isSpace(char c) {
        return Character.isWhitespace(c) || Character.isSpaceChar(c);
    }

    /** Takes 128 MiB and up to seconds. words: normalized. */
    static byte[] accountKey(byte[] words, byte[] seed) {
        byte[] salt = AccountCrypto.join(AccountCrypto.label("account"), seed);
        byte[] key = AccountCrypto.scrypt(words, salt);
        AccountCrypto.erase(salt);
        if (key == null) {
            throw new Refusal("no_memory");
        }
        return key;
    }

    static String newJoinCode() {
        StringBuilder code = new StringBuilder();
        for (byte number : AccountCrypto.random(20)) {
            code.append(ALPHABET.charAt(number & 31));
        }
        return code.toString();
    }

    static String normalizeCode(String typed, int length) {
        StringBuilder code = new StringBuilder();
        for (int i = 0; i < typed.length(); i++) {
            char c = Character.toUpperCase(typed.charAt(i));
            if (isSpace(c) || c == '-') {
                continue;
            }
            c = c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c;
            if (ALPHABET.indexOf(c) < 0 || code.length() == length) {
                throw new Refusal("bad_code");
            }
            code.append(c);
        }
        if (code.length() != length) {
            throw new Refusal("bad_code");
        }
        return code.toString();
    }

    /** In groups of four. */
    static String printed(String code) {
        StringBuilder text = new StringBuilder(code);
        for (int i = (code.length() - 1) / 4 * 4; i > 0; i -= 4) {
            text.insert(i, '-');
        }
        return text.toString();
    }

    private static int recoveryCodeCheck(byte[] seed) {
        byte[] hash = sha256(AccountCrypto.label("recovery-code"), seed);
        return (hash[0] & 0xff) << 4 | (hash[1] & 0xff) >> 4;
    }

    static String recoveryCode(byte[] seed) {
        int check = recoveryCodeCheck(seed);
        byte[] bits = AccountCrypto.join(seed, new byte[] {(byte) (check >> 4), (byte) (check << 4), 0});
        StringBuilder code = new StringBuilder();
        for (int at = 0; at < 140; at += 5) {
            int two = (bits[at / 8] & 0xff) << 8 | bits[at / 8 + 1] & 0xff;
            code.append(ALPHABET.charAt(two >> (11 - at % 8) & 31));
        }
        return printed(code.toString());
    }

    static byte[] readRecoveryCode(String typed) {
        String code = normalizeCode(typed, 28);
        byte[] bits = new byte[18];
        for (int i = 0; i < 140; i++) {
            bits[i / 8] |= (byte) ((ALPHABET.indexOf(code.charAt(i / 5)) >> (4 - i % 5) & 1) << (7 - i % 8));
        }
        byte[] seed = Arrays.copyOf(bits, 16);
        if (((bits[16] & 0xff) << 4 | (bits[17] & 0xff) >> 4) != recoveryCodeCheck(seed)) {
            throw new Refusal("bad_code");
        }
        return seed;
    }

    // Mailbox addresses, and the keys behind a join code and a recovery key

    static String topicOf(byte[] secret) {
        return hex(Arrays.copyOf(sha256(AccountCrypto.label("topic"), secret), 16));
    }

    static JoinKeys joinKeys(String code) {
        byte[] secret = ascii(code);
        return new JoinKeys(AccountCrypto.derive(secret, "join-listen"), AccountCrypto.derive(secret, "join-request"),
                AccountCrypto.derive(secret, "join-answer"));
    }

    static byte[] recoveryKey(byte[] seed) {
        return AccountCrypto.derive(seed, "recovery");
    }

    static String recoveryCheck(byte[] recoveryKey) {
        return hex(sha256(AccountCrypto.label("recovery-check"), recoveryKey));
    }

    static RecoveryKeys recoveryKeys(byte[] recoveryKey) {
        return new RecoveryKeys(AccountCrypto.derive(recoveryKey, "recovery-listen"), AccountCrypto.derive(recoveryKey, "recovery-request"));
    }

    // Envelopes

    static byte[] sealDevice(byte[] from, byte[] to, byte[] text) {
        return sealDevice(from, to, text, AccountCrypto.random(AccountCrypto.NONCE));
    }

    static byte[] sealDevice(byte[] from, byte[] to, byte[] text, byte[] nonce) {
        byte[] sender = publicOf(from);
        byte[] head = AccountCrypto.join(new byte[] {1}, sender);
        byte[] key = agree(from, to, "envelope", sender, to);
        return AccountCrypto.join(head, nonce, sealOnce(key, nonce, AccountCrypto.join(head, to), text));
    }

    static Opened openDevice(byte[] mine, byte[] envelope) {
        checkSize(envelope, 1 + 32, (byte) 1);
        byte[] sender = Arrays.copyOfRange(envelope, 1, 33);
        byte[] receiver = publicOf(mine);
        byte[] key = agree(mine, sender, "envelope", sender, receiver);
        return new Opened(hex(sender), openOnce(key, Arrays.copyOfRange(envelope, 33, 45),
                AccountCrypto.join(Arrays.copyOf(envelope, 33), receiver), Arrays.copyOfRange(envelope, 45, envelope.length)));
    }

    /** With a key that nothing else uses. */
    private static byte[] sealOnce(byte[] key, byte[] nonce, byte[] extra, byte[] text) {
        try {
            return AccountCrypto.encrypt(key, nonce, extra, text);
        } finally {
            AccountCrypto.erase(key);
        }
    }

    private static byte[] openOnce(byte[] key, byte[] nonce, byte[] extra, byte[] sealed) {
        try {
            return orUnreadable(AccountCrypto.decrypt(key, nonce, extra, sealed));
        } finally {
            AccountCrypto.erase(key);
        }
    }

    static byte[] sealShared(byte kind, byte[] key, byte[] text) {
        byte[] nonce = AccountCrypto.random(AccountCrypto.NONCE);
        byte[] head = {kind};
        return AccountCrypto.join(head, nonce, AccountCrypto.encrypt(key, nonce, head, text));
    }

    static byte[] openShared(byte kind, byte[] key, byte[] envelope) {
        checkSize(envelope, 1, kind);
        return orUnreadable(AccountCrypto.decrypt(key, Arrays.copyOfRange(envelope, 1, 13), new byte[] {kind},
                Arrays.copyOfRange(envelope, 13, envelope.length)));
    }

    private static void checkSize(byte[] envelope, int head, byte kind) {
        if (envelope.length > MAX_ENVELOPE) {
            throw new Refusal("too_large");
        }
        if (envelope.length < head + AccountCrypto.NONCE + AccountCrypto.TAG || envelope[0] != kind) {
            throw new Refusal("unreadable");
        }
    }

    /** A secret in the list: the seed for a client ("seed"), the recovery key for a host ("host-recovery"). */
    static byte[] sealSecret(String name, byte[] secret, byte[] to) {
        return sealSecret(name, secret, to, AccountCrypto.random(32));
    }

    static byte[] sealSecret(String name, byte[] secret, byte[] to, byte[] ephemeral) {
        // The key is used once, so the nonce is constant
        byte[] sender = publicOf(ephemeral);
        byte[] key = agree(ephemeral, to, name, sender, to);
        return AccountCrypto.join(sender, sealOnce(key, new byte[AccountCrypto.NONCE], new byte[0], secret));
    }

    static byte[] openSecret(String name, byte[] mine, byte[] sealed) {
        byte[] sender = Arrays.copyOf(sealed, 32);
        byte[] key = agree(mine, sender, name, sender, publicOf(mine));
        return openOnce(key, new byte[AccountCrypto.NONCE], new byte[0], Arrays.copyOfRange(sealed, 32, Math.max(sealed.length, 32)));
    }

    // Fields

    static boolean isHex(Object value, int bytes) {
        return value instanceof String text && text.length() == bytes * 2 && allOf(text, c -> (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    }

    private static boolean allOf(String text, Predicate<Character> valid) {
        for (int i = 0; i < text.length(); i++) {
            if (!valid.test(text.charAt(i))) {
                return false;
            }
        }
        return true;
    }

    /** Null if it is none, not in its only right form, or too long. */
    static byte[] readBase64(Object value, int max) {
        ByteString bytes = value instanceof String text && !text.isEmpty() ? ByteString.decodeBase64(text) : null;
        return bytes == null || bytes.size() > max || !bytes.base64().equals(value) ? null : bytes.toByteArray();
    }

    /** Whether it parses and has the only encoding that counts. One in a list may be invalid: it pairs nobody. */
    static boolean isCertificate(String certificate) {
        ByteString der = ByteString.decodeBase64(certificate);
        return der != null && AccountCrypto.isCertificate(der.toByteArray());
    }

    private static boolean isCount(Object number, long max) {
        long count = Json.of("", number).number("", 0);
        return count >= 1 && count <= max;
    }

    private static boolean isHidden(int c) {
        return c <= 0x1f || (c >= 0x7f && c <= 0x9f) || (c >= 0x200b && c <= 0x200f) || (c >= 0x2028 && c <= 0x202e) ||
                (c >= 0x2060 && c <= 0x206f) || c == 0xfeff;
    }

    private static boolean isName(Object value) {
        return value instanceof String name && !name.isEmpty() && name.getBytes(StandardCharsets.UTF_8).length <= MAX_NAME &&
                allOf(name, c -> !isHidden(c));
    }

    /** sealed: with the secret that only a list has. */
    private static boolean isDevice(Json device, boolean sealed) {
        if (!(device.get("kind") instanceof String kind) || !isHex(device.get("key"), 32)) {
            return false;
        }
        if (!kind.equals("client") && !kind.equals("host")) {
            return true; // of a newer version: kept, without any right
        }
        return isName(device.get("name")) && readBase64(device.get("certificate"), MAX_CERTIFICATE) != null &&
                (kind.equals("client") ? !sealed || isHex(device.get("seed"), 64)
                                       : isHex(device.get("topic"), 16) && (!sealed || isHex(device.get("recovery"), 80)));
    }

    /** A device that asks to join. */
    private static boolean isJoiner(Json device) {
        String kind = device.text("kind");
        if ((!kind.equals("client") && !kind.equals("host")) || !isDevice(device, false)) {
            return false;
        }
        byte[] any = new byte[32];
        any[0] = 1;
        // Without a shared secret nothing can be sealed for it
        return AccountCrypto.agree(any, raw(device.text("key"))) != null && isCertificate(device.text("certificate"));
    }

    /** Makes a name that a list may hold. */
    static String fitName(String name) {
        StringBuilder fit = new StringBuilder();
        int bytes = 0;
        for (int i = 0; i < name.length(); ) {
            int c = name.codePointAt(i);
            i += Character.charCount(c);
            if (c >= 0xd800 && c <= 0xdfff) {
                c = 0xfffd; // half a pair
            }
            bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
            if (bytes > MAX_NAME) {
                break;
            }
            if (isHidden(c)) {
                bytes -= c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
            }
            else {
                fit.appendCodePoint(c);
            }
        }
        String trimmed = fit.toString().trim();
        return trimmed.isEmpty() ? "?" : trimmed;
    }

    /** What a host says of itself, without the addresses that lead nowhere or to this device. */
    static List<Address> usableAddresses(List<Object> addresses) {
        List<Address> usable = new ArrayList<>();
        for (Object entry : addresses) {
            if (usable.size() < MAX_ADDRESSES && entry instanceof Json address && isCount(address.get("port"), 65535) &&
                    isUsable(address.text("ip"))) {
                usable.add(new Address(address.text("ip"), (int) address.number("port", 0)));
            }
        }
        return usable;
    }

    /** In the one form that every program reads alike. */
    static boolean isIpv4(String ip) {
        String part = "(25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)";
        return ip.matches(part + "(\\." + part + "){3}");
    }

    private static boolean isUsable(String ip) {
        boolean v6 = ip.contains(":");
        if (ip.isEmpty() || !allOf(ip, c -> v6 ? c == ':' || c == '.' || Character.digit(c, 16) >= 0 && c < 0x80 : c == '.' || (c >= '0' && c <= '9'))) {
            return false;
        }
        if (!v6 && !isIpv4(ip)) {
            return false; // before InetAddress, which asks a DNS server for a text that is no address
        }
        byte[] bytes;
        try {
            // Checks it without asking a DNS server for a text that is no address, as InetAddress may
            String canonical = new HttpUrl.Builder().scheme("http").host(ip).build().host();
            if (v6 && !canonical.contains(":")) {
                return false; // an IPv4 address inside of IPv6
            }
            bytes = InetAddress.getByName(canonical).getAddress();
        } catch (IllegalArgumentException | UnknownHostException e) {
            return false;
        }
        int first = bytes[0] & 0xff, second = bytes[1] & 0xff;
        if (!v6) {
            return first != 0 && first != 127 && !(first == 169 && second == 254) && first < 224;
        }
        if (bytes.length != 16) {
            return false;
        }
        boolean low = Arrays.equals(Arrays.copyOf(bytes, 12), new byte[12]); // in ::/96
        return !low && first != 0xff && !(first == 0xfe && (second & 0xc0) == 0x80);
    }

    // The list. One that was read has no device that it also removes.

    static Json readList(byte[] bytes) {
        if (bytes.length > MAX_LIST) {
            throw new Refusal("too_large");
        }
        Json list = Json.parse(bytes);
        long format = list.number("format", 0);
        if (format > 1) {
            throw new Refusal("newer_format");
        }
        if (format != 1 || !isCount(list.get("version"), MAX_VERSION) || !isHex(list.get("key"), 32) || !isHex(list.get("recovery_check"), 32) ||
                !allOf(list, "devices", MAX_DEVICES, device -> isDevice(device, true)) ||
                !allOf(list, "removed", MAX_REMOVED, entry -> isHex(entry.get("key"), 32) && isHex(entry.get("certificate"), 32)) ||
                !allOf(list, "links", MAX_LINKS,
                        link -> isHex(link.get("from"), 32) && isHex(link.get("to"), 32) && isHex(link.get("signature"), 64)) ||
                !isUnique(list, "key") || !isUnique(list, "certificate") || !isUnique(list, "topic")) {
            throw new Refusal("malformed");
        }

        Set<String> removed = keysOf(list, "removed");
        List<Json> left = new ArrayList<>();
        for (Json device : list.objects("devices")) {
            if (!removed.contains(device.text("key"))) {
                left.add(device);
            }
        }
        list.put("devices", left);
        return list;
    }

    private static boolean allOf(Json list, String field, int max, Predicate<Json> valid) {
        List<Json> objects = list.objects(field);
        if (!(list.get(field) instanceof List<?> entries) || entries.size() > max || objects.size() != entries.size()) {
            return false;
        }
        for (Json object : objects) {
            if (!valid.test(object)) {
                return false;
            }
        }
        return true;
    }

    private static boolean isUnique(Json list, String field) {
        Set<Object> seen = new HashSet<>();
        for (Json device : list.objects("devices")) {
            if (device.containsKey(field) && !seen.add(device.get(field))) {
                return false;
            }
        }
        return true;
    }

    /** field: "devices" or "removed". */
    static Set<String> keysOf(Json list, String field) {
        Set<String> keys = new HashSet<>();
        for (Json entry : list.objects(field)) {
            keys.add(entry.text("key"));
        }
        return keys;
    }

    static List<Json> devicesOf(Json list) {
        return list.objects("devices");
    }

    static List<Json> hostsOf(Json list) {
        List<Json> hosts = new ArrayList<>();
        for (Json device : devicesOf(list)) {
            if (device.text("kind").equals("host")) {
                hosts.add(device);
            }
        }
        return hosts;
    }

    /** Empty if there is none. */
    static Json deviceOf(Json list, String key) {
        for (Json device : devicesOf(list)) {
            if (device.text("key").equals(key)) {
                return device;
            }
        }
        return new Json();
    }

    static long versionOf(Json list) {
        return list.number("version", 0);
    }

    /** What an answer carries, unchecked. Null if it carries none. */
    static Signed readSigned(Json answer) {
        byte[] list = readBase64(answer.get("list"), MAX_LIST);
        return list != null && isHex(answer.get("signature"), 64) ? new Signed(list, raw(answer.text("signature"))) : null;
    }

    /** Refuses what a reader would. */
    static Signed signList(Json content, byte[] key) {
        Json list = new Json(content);
        list.put("format", 1);
        list.put("key", hex(signerOf(key)));
        byte[] bytes = list.write();
        readList(bytes);
        return new Signed(bytes, sign(key, "list", bytes));
    }

    static Json signLink(byte[] from, byte[] to) {
        byte[] old = signerOf(from);
        return Json.of("from", hex(old), "to", hex(to), "signature", hex(sign(from, "link", old, to)));
    }

    /** Whether signed replacements lead from one key to the other. */
    static boolean leadsTo(List<Json> links, String from, String to) {
        List<String> reached = new ArrayList<>(Collections.singletonList(from));
        for (int i = 0; i < reached.size(); i++) {
            String key = reached.get(i);
            for (Json link : links) {
                String next = link.text("to");
                if (link.text("from").equals(key) && !reached.contains(next) &&
                        verify(raw(key), raw(link.text("signature")), "link", raw(key), raw(next))) {
                    reached.add(next);
                }
            }
        }
        return reached.contains(to);
    }

    /** key: the account key that a member trusts. mine: the list it has, null right after joining. */
    static String judgeList(String key, byte[] mine, Signed theirs) {
        Json list = readList(theirs.list);
        if (!verify(raw(list.text("key")), theirs.signature, "list", theirs.list)) {
            return "bad_signature";
        }
        if (!leadsTo(list.objects("links"), key, list.text("key"))) {
            return "unknown_key";
        }
        if (mine == null) {
            return "accepted";
        }
        long version = versionOf(readList(mine));
        if (versionOf(list) != version) {
            return versionOf(list) > version ? "accepted" : "older";
        }
        return Arrays.equals(theirs.list, mine) ? "same" : "conflict";
    }

    /** A list for someone who has none yet: signed by exactly this key, since links would lead to any other. */
    private static boolean isFirstList(String key, Signed list) {
        try {
            return judgeList(key, null, list).equals("accepted") && readList(list.list).text("key").equals(key);
        } catch (Refusal refusal) {
            return false;
        }
    }

    /**
     * The private key of a list that an editor may merge; null if it may not. key: the one the editor trusts, whose private half is
     * own. words: those of the other list.
     */
    static byte[] mergeKey(String key, byte[] own, byte[] device, byte[] words, Signed theirs) {
        Json list = readList(theirs.list);
        String signer = list.text("key");
        if (!verify(raw(signer), theirs.signature, "list", theirs.list)) {
            return null;
        }
        if (signer.equals(key)) {
            return own;
        }
        Json entry = deviceOf(list, hex(publicOf(device)));
        if (!entry.text("kind").equals("client")) {
            return null;
        }
        byte[] seed;
        try {
            seed = openSecret("seed", device, raw(entry.text("seed")));
        } catch (Refusal refusal) {
            return null;
        }
        byte[] made;
        try {
            made = accountKey(words, seed);
        } finally {
            AccountCrypto.erase(seed);
        }
        if (!hex(signerOf(made)).equals(signer)) {
            AccountCrypto.erase(made);
            return null;
        }
        return made;
    }

    static MergeAsks mergeAsks(Json mine, Json theirs) {
        Set<String> gone = keysOf(mine, "removed");
        Set<String> goneThere = keysOf(theirs, "removed");
        Set<String> known = keysOf(mine, "devices");
        known.addAll(gone);
        List<String> added = new ArrayList<>(), removed = new ArrayList<>();
        for (Json device : devicesOf(theirs)) {
            if (!known.contains(device.text("key"))) {
                added.add(device.text("key"));
            }
        }
        for (Json device : devicesOf(mine)) {
            if (goneThere.contains(device.text("key"))) {
                removed.add(device.text("key"));
            }
        }
        return new MergeAsks(added, removed, added.isEmpty() && gone.containsAll(goneThere) &&
                leadsTo(mine.objects("links"), theirs.text("key"), mine.text("key")) && versionOf(theirs) < versionOf(mine));
    }

    /** One entry for each id: the last one, at the place of the first. */
    @SafeVarargs
    private static List<Json> unite(Function<Json, String> id, List<Json>... lists) {
        Map<String, Json> all = new LinkedHashMap<>();
        for (List<Json> list : lists) {
            for (Json entry : list) {
                all.put(id.apply(entry), entry);
            }
        }
        return new ArrayList<>(all.values());
    }

    static <T> List<T> lastOf(List<T> list, int max) {
        return new ArrayList<>(list.subList(Math.max(0, list.size() - max), list.size()));
    }

    static Merged mergeLists(Json mine, Json theirs, Map<String, Boolean> stays) {
        Function<Json, String> byKey = entry -> entry.text("key");
        MergeAsks asks = mergeAsks(mine, theirs);
        if (!stays.keySet().containsAll(asks.added) || !stays.keySet().containsAll(asks.removed)) {
            throw new Refusal("undecided");
        }

        Set<String> gone = keysOf(mine, "removed");
        List<Json> devices = new ArrayList<>(), left = new ArrayList<>();
        Set<String> certificates = new HashSet<>();
        for (Json device : unite(byKey, devicesOf(theirs), devicesOf(mine))) { // for one key, our entry
            String key = device.text("key"), certificate = device.text("certificate");
            if (!gone.contains(key) && !Boolean.FALSE.equals(stays.get(key))) {
                devices.add(device);
                if (!certificate.isEmpty() && !certificates.add(certificate)) {
                    throw new Refusal("undecided"); // one computer with two keys
                }
            }
            else if (!certificate.isEmpty()) {
                left.add(Json.of("key", key, "certificate", fingerprint(certificate)));
            }
        }

        Json list = new Json(mine);
        list.put("devices", devices);
        Set<String> kept = keysOf(list, "devices");
        List<Json> removed = new ArrayList<>();
        for (Json entry : unite(byKey, theirs.objects("removed"), mine.objects("removed"), left)) {
            if (!kept.contains(entry.text("key"))) {
                removed.add(entry);
            }
        }
        long version = Math.max(versionOf(mine), versionOf(theirs)) + 1;
        if (version > MAX_VERSION || versionOf(theirs) - versionOf(mine) > MAX_VERSION_STEP) {
            throw new Refusal("version_limit");
        }

        // Nobody who leaves may know the secrets of the key that signs. Our old key of a computer that joined again is no other device.
        Set<String> ours = keysOf(mine, "devices");
        Predicate<Json> safe = other -> {
            for (Json device : devicesOf(other)) {
                String key = device.text("key");
                if (!kept.contains(key) && !(ours.contains(key) && certificates.contains(device.text("certificate")))) {
                    return false;
                }
            }
            return true;
        };
        boolean toMine = leadsTo(mine.objects("links"), theirs.text("key"), mine.text("key"));
        boolean toTheirs = leadsTo(theirs.objects("links"), mine.text("key"), theirs.text("key"));
        String signer = toMine && safe.test(mine) && (!toTheirs || safe.test(theirs)) ? "mine"
                : toTheirs && !toMine && safe.test(theirs) ? "theirs" : "new";

        list.put("version", version);
        list.put("removed", lastOf(removed, MAX_REMOVED));
        list.put("links", lastOf(unite(link -> link.text("from") + link.text("to"), theirs.objects("links"), mine.objects("links")), MAX_LINKS));
        return new Merged(list, signer);
    }

    /** What the host answered. host: the key that was asked. */
    static Json readAnswer(byte[] mine, String host, String id, byte[] envelope) {
        Opened opened = openDevice(mine, envelope);
        if (!opened.sender.equals(host)) {
            throw new Refusal("wrong_sender");
        }
        Json answer = Json.parse(opened.text);
        if (!id.equals(answer.get("reply_to")) || !(answer.get("code") instanceof String)) {
            throw new Refusal("wrong_answer");
        }
        return answer;
    }

    // Joining

    static String joinCommit(byte[] nonce) {
        return hex(sha256(AccountCrypto.label("join-commit"), nonce));
    }

    static String joinCheck(byte[] join, byte[] waiting, byte[] nonce) {
        byte[] hash = sha256(AccountCrypto.label("join-check"), AccountCrypto.sha256(join), AccountCrypto.sha256(waiting), nonce);
        String digits = Long.toString(Long.parseLong(hex(Arrays.copyOf(hash, 4)), 16) % 1000000);
        return "000000".substring(digits.length()) + digits;
    }

    // Tunnels, section 11. This side is the client

    static final int MAX_CANDIDATES = 4;

    record TunnelKeys(byte[] fromClient, byte[] fromHost) {}

    /** key: the public half of the one made for this tunnel. ports: in the order of the library's Service. */
    static Json tunnelOffer(byte[] key, List<Address> candidates, int[] ports) {
        List<Json> addresses = new ArrayList<>();
        for (Address candidate : candidates) {
            addresses.add(Json.of("ip", candidate.ip, "port", candidate.port));
        }
        return Json.of("key", hex(key), "candidates", addresses, "ports", Json.of("http", ports[0], "https", ports[1], "rtsp", ports[2],
                "video", ports[3], "control", ports[4], "audio", ports[5]));
    }

    /** Whether a STUN server may be there: whoever answers for its name could send us to the local network. */
    static boolean isPublic(InetAddress address) {
        byte[] bytes = address.getAddress();
        int first = bytes[0] & 0xff, second = bytes[1] & 0xff;
        if (bytes.length != 4) {
            return (first & 0xe0) == 0x20;
        }
        return first != 0 && first != 10 && first != 127 && first < 224 && !(first == 100 && (second & 0xc0) == 64) && !(first == 169 && second == 254) &&
                !(first == 172 && (second & 0xf0) == 16) && !(first == 192 && second == 168);
    }

    /** Of what a host answered. The tunnel itself leaves out those that are not public. */
    static List<Address> tunnelCandidates(Json tunnel) {
        List<Address> candidates = new ArrayList<>();
        for (Object entry : tunnel.list("candidates")) {
            if (!(entry instanceof Json address) || address.text("ip").isEmpty() || !isCount(address.get("port"), 65535)) {
                throw new Refusal("malformed");
            }
            candidates.add(new Address(address.text("ip"), (int) address.number("port", 0)));
        }
        if (!isHex(tunnel.get("key"), 32) || candidates.isEmpty() || candidates.size() > MAX_CANDIDATES) {
            throw new Refusal("malformed");
        }
        return candidates;
    }

    /** mine, theirs: made for this tunnel. device, host: those of the list, device private and host public. */
    static TunnelKeys tunnelKeys(byte[] mine, byte[] theirs, byte[] device, byte[] host) {
        byte[] secret = orUnreadable(AccountCrypto.agree(mine, theirs));
        try {
            byte[] context = AccountCrypto.join(publicOf(mine), theirs, publicOf(device), host);
            return new TunnelKeys(AccountCrypto.derive(secret, "tunnel-client", context), AccountCrypto.derive(secret, "tunnel-host", context));
        } finally {
            AccountCrypto.erase(secret);
        }
    }

    /** The side that shows the code. The caller sets waiting after the first join, before anything else comes. */
    static final class JoinShown {
        final String code;
        byte[] waiting;
        byte[] join;
        boolean over;
        Long approvedAt; // seconds since the code was shown

        JoinShown(String code) {
            this.code = code;
        }

        boolean ended(long now) {
            return over || now >= (approvedAt != null ? approvedAt + APPROVED_SECONDS : JOIN_SECONDS);
        }

        JoinStep receive(long now, byte[] envelope) {
            if (ended(now)) {
                return new JoinStep("refused");
            }
            byte[] bytes = openShared(JOIN, joinKeys(code).request, envelope);
            Json message = Json.parse(bytes);
            if (message.text("type").equals("join") && isHex(message.get("id"), 16) && isHex(message.get("commit"), 32) &&
                    isJoiner(message.object("device"))) {
                if (join == null) {
                    join = bytes;
                }
                if (Arrays.equals(join, bytes)) {
                    return new JoinStep("waiting");
                }
            }
            else if (message.text("type").equals("open") && isHex(message.get("nonce"), 32) && join != null) {
                Json first = Json.parse(join);
                byte[] nonce = raw(message.text("nonce"));
                if (first.text("id").equals(message.get("id")) && first.text("commit").equals(joinCommit(nonce))) {
                    return new JoinStep(approvedAt != null ? "joined" : "waiting", joinCheck(join, waiting, nonce), null);
                }
            }
            over = true; // any surprise: the code is spent
            return new JoinStep("refused");
        }
    }

    /** The new device. */
    static final class JoinTyped {
        final String code;
        final byte[] join;
        final byte[] nonce;
        final byte[] device;
        byte[] waiting;
        boolean over;

        JoinTyped(String code, byte[] join, byte[] nonce, byte[] device) {
            this.code = code;
            this.join = join;
            this.nonce = nonce;
            this.device = device;
        }

        /** What "accepted" brings counts only once the person said that both numbers are equal. */
        JoinStep receive(byte[] envelope) {
            Json sent = Json.parse(join);
            byte[] bytes = openShared(JOIN, joinKeys(code).answer, envelope);
            Json answer = Json.parse(bytes);
            if (!sent.text("id").equals(answer.get("reply_to"))) {
                throw new Refusal("wrong_answer");
            }
            if (over) {
                return new JoinStep("ended");
            }
            if (answer.text("code").equals("waiting") && isHex(answer.get("nonce"), 32) && isHex(answer.get("account"), 32)) {
                if (waiting == null) {
                    waiting = bytes; // only the first: a second one could be made to give any number
                }
                if (Arrays.equals(waiting, bytes)) {
                    return new JoinStep("waiting", joinCheck(join, waiting, nonce), null);
                }
            }
            else if (answer.text("code").equals("joined") && waiting != null) {
                Signed list = readSigned(answer);
                if (list != null && isFirstList(Json.parse(waiting).text("account"), list) && isForUs(readList(list.list), sent.object("device"))) {
                    return new JoinStep("accepted", "", list);
                }
            }
            over = true;
            return new JoinStep("ended");
        }

        private boolean isForUs(Json list, Json asked) {
            Json entry = deviceOf(list, asked.text("key"));
            for (String field : new String[] {"kind", "certificate", "topic"}) {
                if (entry.isEmpty() || !Objects.equals(entry.get(field), asked.get(field))) {
                    return false;
                }
            }
            try {
                return recoveryCheck(recoveryOf(entry, device)).equals(list.text("recovery_check"));
            } catch (Refusal refusal) {
                return false; // a secret that doesn't open
            }
        }
    }

    // Invitation links

    private static final Pattern INVITE_LINK = Pattern.compile(
            "(?:https://[^\\s#]+/invite/#|" + Pattern.quote(BuildConfig.INVITE_SCHEME) + ":invite/)?([A-Za-z0-9_-]{44})");

    /** The 33 bytes of the code in a link, or of the code alone. */
    static byte[] readInvite(String text) {
        if (text.length() > MAX_INVITE_LINK) {
            throw new Refusal("bad_code");
        }
        int start = 0, end = text.length();
        while (start < end && isLinkSpace(text.charAt(start))) {
            start++;
        }
        while (end > start && isLinkSpace(text.charAt(end - 1))) {
            end--;
        }
        Matcher link = INVITE_LINK.matcher(text.substring(start, end));
        ByteString code = link.matches() ? ByteString.decodeBase64(link.group(1)) : null;
        if (code == null) {
            throw new Refusal("bad_code");
        }
        if (code.getByte(0) != 1) {
            throw new Refusal("unknown_version");
        }
        return code.toByteArray();
    }

    private static boolean isLinkSpace(char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    static InviteKeys inviteKeys(byte[] code) {
        return new InviteKeys(hex(Arrays.copyOfRange(code, 1, 17)), AccountCrypto.derive(code, "invite-request"), AccountCrypto.derive(code, "invite-answer"));
    }

    static byte[] openInvite(byte[] key, byte[] envelope) {
        if (envelope.length > MAX_INVITE_ENVELOPE) {
            throw new Refusal("too_large");
        }
        return openShared(INVITE, key, envelope);
    }

    static String inviteCommit(byte[] nonce) {
        return hex(sha256(AccountCrypto.label("invite-commit"), nonce));
    }

    static String inviteHost(byte[] salt, byte[] certificate) {
        return hex(sha256(AccountCrypto.label("invite-host"), salt, certificate));
    }

    static String inviteCheck(byte[] ask, byte[] waiting, byte[] nonce) {
        byte[] hash = sha256(AccountCrypto.label("invite-check"), AccountCrypto.sha256(ask), AccountCrypto.sha256(waiting), nonce);
        String digits = Long.toString(Long.parseLong(hex(Arrays.copyOf(hash, 4)), 16) % 10000);
        return "0000".substring(digits.length()) + digits;
    }

    /** What a friend asked with a link. */
    static final class InviteAsked {
        final InviteKeys keys;
        final byte[] ask;
        final byte[] nonce;
        private byte[] waiting;
        private boolean over;

        InviteAsked(byte[] code, byte[] ask, byte[] nonce) {
            this.keys = inviteKeys(code);
            this.ask = ask;
            this.nonce = nonce;
        }

        InviteStep receive(byte[] envelope) {
            byte[] bytes = openInvite(keys.answer, envelope);
            Json answer = Json.parse(bytes);
            if (!Json.parse(ask).text("id").equals(answer.get("reply_to"))) {
                throw new Refusal("wrong_answer");
            }
            if (over) {
                return new InviteStep("ended");
            }
            String code = answer.text("code");
            if (code.equals("waiting") && isHex(answer.get("nonce"), 32) && isHex(answer.get("host"), 32)) {
                if (waiting == null) {
                    waiting = bytes; // only the first: another one could be made to give any number
                }
                if (Arrays.equals(waiting, bytes)) {
                    return new InviteStep("waiting", inviteCheck(ask, waiting, nonce), null);
                }
            }
            over = true;
            if (code.equals("refused") || code.equals("busy")) {
                return new InviteStep(code);
            }
            return code.equals("approved") && waiting != null && isName(answer.get("name")) && isPromised(answer)
                    ? new InviteStep("approved", "", answer) : new InviteStep("ended");
        }

        /** Whether the certificate is the one that the number covers. */
        private boolean isPromised(Json answer) {
            byte[] certificate = readBase64(answer.get("certificate"), MAX_CERTIFICATE);
            return certificate != null && AccountCrypto.isCertificate(certificate) && isHex(answer.get("salt"), 32) &&
                    inviteHost(raw(answer.text("salt")), certificate).equals(Json.parse(waiting).get("host"));
        }
    }

    /** The recovery key that the entry of a device holds. */
    static byte[] recoveryOf(Json entry, byte[] device) {
        if (entry.text("kind").equals("host")) {
            return openSecret("host-recovery", device, raw(entry.text("recovery")));
        }
        byte[] seed = openSecret("seed", device, raw(entry.text("seed")));
        try {
            return recoveryKey(seed);
        } finally {
            AccountCrypto.erase(seed);
        }
    }

    // Recovery

    static Json recoveryRequest(byte[] accountKey, byte[] device) {
        byte[] id = AccountCrypto.random(16);
        return Json.of("type", "recover", "id", hex(id), "key", hex(device), "signature", hex(sign(accountKey, "recover", id, device)));
    }

    /** key: that of the account, made from code and words. */
    static JoinStep recoveryAnswer(byte[] mine, String key, String id, byte[] envelope) {
        Opened opened = openDevice(mine, envelope);
        Json answer = Json.parse(opened.text);
        String code = answer.text("code");
        if (!id.equals(answer.get("reply_to")) || (!code.equals("recovered") && !code.equals("wrong_words"))) {
            throw new Refusal("wrong_answer");
        }
        if (!code.equals("recovered")) {
            return new JoinStep("wrong_words");
        }
        Signed list = readSigned(answer);
        if (list == null) {
            throw new Refusal("malformed");
        }
        if (!isFirstList(key, list)) {
            throw new Refusal("bad_signature");
        }
        if (!deviceOf(readList(list.list), opened.sender).text("kind").equals("host")) {
            throw new Refusal("wrong_sender");
        }
        return new JoinStep("recovered", "", list);
    }
}
