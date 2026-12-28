package com.limelight.remote_ultra;

import static com.limelight.remote_ultra.AccountFormat.hex;
import static com.limelight.remote_ultra.AccountFormat.raw;
import static com.limelight.remote_ultra.AccountVectors.bytes;
import static com.limelight.remote_ultra.AccountVectors.each;
import static com.limelight.remote_ultra.AccountVectors.envelopeOf;
import static com.limelight.remote_ultra.AccountVectors.utf8;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertThrows;
import static org.junit.Assert.assertTrue;

import com.limelight.remote_ultra.AccountFormat.Address;
import com.limelight.remote_ultra.AccountFormat.JoinKeys;
import com.limelight.remote_ultra.AccountFormat.JoinShown;
import com.limelight.remote_ultra.AccountFormat.JoinStep;
import com.limelight.remote_ultra.AccountFormat.JoinTyped;
import com.limelight.remote_ultra.AccountFormat.MergeAsks;
import com.limelight.remote_ultra.AccountFormat.Merged;
import com.limelight.remote_ultra.AccountFormat.Opened;
import com.limelight.remote_ultra.AccountFormat.RecoveryKeys;
import com.limelight.remote_ultra.AccountFormat.Refusal;
import com.limelight.remote_ultra.AccountFormat.Signed;

import org.junit.Test;

import java.io.IOException;
import java.net.InetAddress;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeSet;
import java.util.function.Function;

/** The account's format against the vectors that every implementation must pass. */
public class AccountFormatTest {
    private static String text(byte[] ascii) {
        return new String(ascii, StandardCharsets.US_ASCII);
    }

    private static List<String> wordList(String name) throws IOException {
        return Files.readAllLines(Paths.get("../../packaging", name));
    }

    @Test
    public void typedWords_matchTheVectors() {
        each("codes", "words", row -> assertEquals(row.text("expect"), text(AccountFormat.normalizeWords(row.text("input")))));
    }

    @Test
    public void everyWordOfBothLists_isAccepted() throws IOException {
        for (String name : new String[] {"account-words.txt", "account-words-pt.txt"}) {
            assertEquals(2048, wordList(name).size());
            for (String word : wordList(name)) {
                String words = "river candy " + word + " oxygen madrinha";
                assertEquals(words, text(AccountFormat.normalizeWords(words)));
            }
        }
    }

    @Test
    public void drawnWords_areOfTheLanguage() throws IOException {
        for (boolean portuguese : new boolean[] {false, true}) {
            byte[] drawn = AccountFormat.drawWords(portuguese);
            assertArrayEquals(drawn, AccountFormat.normalizeWords(text(drawn)));
            assertTrue(wordList(portuguese ? "account-words-pt.txt" : "account-words.txt").containsAll(Arrays.asList(text(drawn).split(" "))));
        }
    }

    @Test
    public void accountKeys_matchTheVectors() {
        each("codes", "account", row -> {
            byte[] key = AccountFormat.accountKey(AccountFormat.normalizeWords(row.text("words")), bytes(row, "seed"));
            assertEquals(row.text("private"), hex(key));
            assertEquals(row.text("key"), hex(AccountFormat.signerOf(key)));
        });
    }

    @Test
    public void recoveryCodes_matchTheVectors() {
        each("codes", "recovery", row -> {
            assertEquals(row.text("seed"), hex(AccountFormat.readRecoveryCode(row.text("input"))));
            assertEquals(row.text("printed"), AccountFormat.recoveryCode(bytes(row, "seed")));
        });
    }

    @Test
    public void joinCodes_matchTheVectors() {
        each("codes", "join", row -> assertEquals(row.text("expect"), AccountFormat.normalizeCode(row.text("input"), 20)));
    }

    @Test
    public void newJoinCode_isAcceptedAsPrinted() {
        String code = AccountFormat.newJoinCode();

        assertEquals(24, AccountFormat.printed(code).length());
        assertEquals(code, AccountFormat.normalizeCode(AccountFormat.printed(code), 20));
        assertNotEquals(code, AccountFormat.newJoinCode());
    }

    @Test
    public void sealing_matchesTheVector() {
        each("envelope", "seal", row -> assertEquals(row.text("envelope"),
                hex(AccountFormat.sealDevice(bytes(row, "from"), bytes(row, "to"), utf8(row, "text"), bytes(row, "nonce")))));
    }

    @Test
    public void opening_matchesTheVectors() {
        each("envelope", "open", row -> {
            Opened opened = AccountFormat.openDevice(bytes(row, "private"), envelopeOf(row));
            assertEquals(row.text("sender"), opened.sender());
            assertArrayEquals(utf8(row, "text"), opened.text());
        });
    }

    @Test
    public void answers_matchTheVectors() {
        each("envelope", "answer", row -> assertEquals(row.get("expect"),
                AccountFormat.readAnswer(bytes(row, "private"), row.text("host"), row.text("id"), envelopeOf(row)).get("code")));
    }

    @Test
    public void secrets_matchTheVectors() {
        each("envelope", "secret", row -> {
            byte[] mine = bytes(row, "private");
            byte[] opened = AccountFormat.openSecret(row.text("type"), mine, bytes(row, "sealed"));
            assertEquals(row.text("secret"), hex(opened));
            assertEquals(row.text("sealed"), hex(AccountFormat.sealSecret(row.text("type"), opened, AccountFormat.publicOf(mine), bytes(row, "ephemeral"))));
        });
    }

    @Test
    public void onlyAddressesThatMayLeadToTheHost_areUsed() {
        Json row = AccountVectors.read("envelope").object("addresses");
        List<Json> given = row.objects("given");

        List<Address> usable = AccountFormat.usableAddresses(row.list("given"));

        assertEquals(row.number("usable", 0), usable.size());
        for (int i = 0; i < usable.size(); i++) {
            assertEquals(new Address(given.get(i).text("ip"), (int) given.get(i).number("port", 0)), usable.get(i));
        }
        assertEquals(AccountFormat.MAX_ADDRESSES, AccountFormat.usableAddresses(Collections.nCopies(17, given.get(0))).size());
        // Forms that only some programs read
        for (String ip : new String[] {"127.1", "0x7f000001", "2130706433", "192.0.2.7.", "192.0.2", "::ffff:192.0.2.7", "::ffff:c000:207", "[2001:db8::7]",
                "2001:db8::7::1", ":", "1:2", "192.0.2.7:1", "febf::1", "\u0661.2.3.4"}) {
            assertTrue(ip, AccountFormat.usableAddresses(Collections.singletonList(Json.of("ip", ip, "port", 1))).isEmpty());
        }
    }

    /** Alone, as InetAddress would ask a DNS server for the others, which Android doesn't let the main thread do. */
    @Test
    public void onlyFourWholeNumbers_areAnIpv4Address() {
        assertTrue(AccountFormat.isIpv4("192.0.2.7") && AccountFormat.isIpv4("0.0.0.0") && AccountFormat.isIpv4("255.249.199.99"));
        for (String ip : new String[] {"192.0.2.7.", "192.0.2.", "192.0.2", "192.0.2.7.1", ".192.0.2.7", "192.0..7", "256.0.2.7", "192.0.02.7", "192.0.2.7\n", ""}) {
            assertFalse(ip, AccountFormat.isIpv4(ip));
        }
    }

    @Test
    public void judging_matchesTheVectors() {
        Json lists = AccountVectors.read("list").object("lists");
        each("list", "judge", row -> {
            Json mine = row.object("mine");
            byte[] list = row.containsKey("list_hex") ? bytes(row, "list_hex") : utf8(row, "list");
            byte[] spaces = " ".repeat((int) row.number("spaces", 0)).getBytes(StandardCharsets.US_ASCII);
            String code;
            try {
                code = AccountFormat.judgeList(mine.text("key"), mine.text("list").isEmpty() ? null : utf8(lists, mine.text("list")),
                        new Signed(AccountCrypto.join(list, spaces), bytes(row, "signature")));
            } catch (Refusal refusal) {
                code = refusal.code;
            }
            assertEquals(row.text("expect"), code);
        });
    }

    @Test
    public void whatMayBeMerged_matchesTheVectors() {
        each("list", "may_merge", row -> {
            byte[] own = new byte[32];
            byte[] key = AccountFormat.mergeKey(row.text("key"), own, bytes(row, "private"), AccountFormat.normalizeWords(row.text("words")),
                    new Signed(utf8(row, "list"), bytes(row, "signature")));
            assertEquals(row.flag("expect"), key != null);
            if (key != null && key != own) {
                assertEquals(Json.parse(utf8(row, "list")).text("key"), hex(AccountFormat.signerOf(key)));
            }
        });
    }

    private static TreeSet<String> keys(List<Object> entries) {
        TreeSet<String> keys = new TreeSet<>();
        for (Object entry : entries) {
            keys.add(entry instanceof Json object ? object.text("key") : (String) entry);
        }
        assertEquals(entries.size(), keys.size());
        return keys;
    }

    @Test
    public void merging_matchesTheVectors() {
        each("list", "merge", row -> {
            Json mine = AccountFormat.readList(utf8(row, "mine")), theirs = AccountFormat.readList(utf8(row, "theirs"));
            Json ask = row.object("ask"), expect = row.object("expect");
            assertEquals(new MergeAsks(strings(ask.list("added")), strings(ask.list("removed")), ask.flag("nothing")), AccountFormat.mergeAsks(mine, theirs));
            if (expect.isEmpty()) {
                return;
            }
            Map<String, Boolean> stays = new HashMap<>();
            for (String key : row.object("stays").keySet()) {
                stays.put(key, row.object("stays").flag(key));
            }
            Merged merged;
            try {
                merged = AccountFormat.mergeLists(mine, theirs, stays);
            } catch (Refusal refusal) {
                assertEquals(expect.text("error"), refusal.code);
                return;
            }
            assertEquals("", expect.text("error"));
            Json list = merged.list();
            assertEquals(expect.get("version"), list.get("version"));
            assertEquals(expect.text("signer"), merged.signer());
            assertEquals(keys(expect.list("devices")), keys(list.list("devices")));
            assertEquals(keys(expect.list("removed")), keys(list.list("removed")));
            assertEquals(expect.number("links", -1), list.list("links").size());
            if (expect.containsKey("first_link")) {
                assertEquals(expect.text("first_link"), list.objects("links").get(0).text("from"));
            }
            for (Json device : AccountFormat.devicesOf(list)) {
                Json ours = AccountFormat.deviceOf(mine, device.text("key"));
                assertTrue(ours.isEmpty() || ours.equals(device));
            }
        });
    }

    private static List<String> strings(List<Object> values) {
        List<String> strings = new ArrayList<>();
        for (Object value : values) {
            strings.add((String) value);
        }
        return strings;
    }

    @Test
    public void joinKeysAndDigits_matchTheVectors() {
        Json join = AccountVectors.read("join"), expect = join.object("keys"), commit = join.object("commit"), check = join.object("check");
        JoinKeys keys = AccountFormat.joinKeys(AccountFormat.normalizeCode(expect.text("code"), 20));

        assertEquals(expect.text("listen"), hex(keys.listen()));
        assertEquals(expect.text("request"), hex(keys.request()));
        assertEquals(expect.text("answer"), hex(keys.answer()));
        assertEquals(expect.text("topic"), AccountFormat.topicOf(keys.listen()));
        assertEquals(commit.text("commit"), AccountFormat.joinCommit(bytes(commit, "nonce")));
        assertEquals(check.text("check"), AccountFormat.joinCheck(utf8(check, "join"), utf8(check, "waiting"), bytes(check, "nonce")));
    }

    private static void steps(Json row, Function<Json, JoinStep> receive) {
        for (Json step : row.objects("steps")) {
            JoinStep result = new JoinStep("");
            String error = "";
            try {
                result = receive.apply(step);
            } catch (Refusal refusal) {
                error = refusal.code;
            }
            assertEquals(step.text("name"), step.text("error"), error);
            assertEquals(step.text("name"), step.text("expect"), result.code());
            assertEquals(step.text("name"), step.text("check"), result.check());
        }
    }

    @Test
    public void showingACode_matchesTheVectors() {
        each("join", "receive", row -> {
            JoinShown session = new JoinShown(AccountFormat.normalizeCode(row.text("code"), 20));
            session.waiting = utf8(row, "waiting");
            steps(row, step -> {
                session.approvedAt = step.containsKey("approved_at") ? step.number("approved_at", 0) : null;
                return session.receive(step.number("at", 0), bytes(step, "envelope"));
            });
        });
    }

    @Test
    public void typingACode_matchesTheVectors() {
        each("join", "answer", row -> {
            JoinTyped session = new JoinTyped(AccountFormat.normalizeCode(row.text("code"), 20), utf8(row, "join"), bytes(row, "nonce"), bytes(row, "private"));
            steps(row, step -> session.receive(bytes(step, "envelope")));
        });
    }

    @Test
    public void recoveryKeysAndAddress_matchTheVectors() {
        Json expect = AccountVectors.read("recovery").object("keys");
        RecoveryKeys keys = AccountFormat.recoveryKeys(bytes(expect, "recovery"));

        assertEquals(expect.text("recovery"), hex(AccountFormat.recoveryKey(bytes(expect, "seed"))));
        assertEquals(expect.text("check"), AccountFormat.recoveryCheck(bytes(expect, "recovery")));
        assertEquals(expect.text("listen"), hex(keys.listen()));
        assertEquals(expect.text("request"), hex(keys.request()));
        assertEquals(expect.text("topic"), AccountFormat.topicOf(keys.listen()));
    }

    /** The host's side, which the client's tests have a small one of. */
    @Test
    public void recoveryAtAHost_matchesTheVectors() {
        each("recovery", "receive", row -> assertEquals(row.text("expect"),
                AccountVectors.recoveryReceive(bytes(row, "private"), row.text("key"), utf8(row, "list"), envelopeOf(row)).code()));
    }

    @Test
    public void recoveryAnswers_matchTheVectors() {
        each("recovery", "answer", row -> assertEquals(row.text("expect"),
                AccountFormat.recoveryAnswer(bytes(row, "private"), row.text("key"), row.text("id"), envelopeOf(row)).code()));
    }

    @Test
    public void tunnel_matchesTheVectors() {
        Json vectors = AccountVectors.read("tunnel"), keys = vectors.object("keys");
        byte[] mine = bytes(keys, "client"), device = bytes(vectors.object("answer"), "private");
        assertEquals(keys.text("client_public"), hex(AccountFormat.publicOf(mine)));

        Json row = vectors.object("answer");
        Json answer = AccountFormat.readAnswer(device, row.text("sender"), Json.parse(utf8(row, "text")).text("reply_to"), envelopeOf(row));
        Json theirs = answer.object("tunnel");
        assertEquals(List.of(new Address("198.51.100.9", 40000)), AccountFormat.tunnelCandidates(theirs));
        AccountFormat.TunnelKeys made = AccountFormat.tunnelKeys(mine, raw(theirs.text("key")), device, raw(row.text("sender")));
        assertEquals(keys.text("from_client"), hex(made.fromClient()));
        assertEquals(keys.text("from_host"), hex(made.fromHost()));

        assertEquals(Json.parse(utf8(vectors.object("ring"), "text")).object("tunnel"), Json.parse(AccountFormat.tunnelOffer(AccountFormat.publicOf(mine),
                List.of(new Address("203.0.113.7", 51234), new Address("2001:db8:1::7", 51235)), new int[] {50001, 50002, 50003, 50004, 50005, 50006}).write()));
    }

    @Test
    public void publicAddresses_matchTheVectors() throws IOException {
        for (Json row : AccountVectors.read("tunnel").objects("addresses")) {
            String ip = row.text("ip");
            // Not what a DNS server gives
            if (row.number("port", 0) == 51234 && (AccountFormat.isIpv4(ip) || ip.contains(":")) && !ip.contains("%") && !ip.startsWith("::ffff:")) {
                assertEquals(ip, row.flag("usable"), AccountFormat.isPublic(InetAddress.getByName(ip)));
            }
        }
    }

    @Test
    public void malformedTunnel_isRefused() {
        String key = "01".repeat(32);
        Json address = Json.of("ip", "198.51.100.9", "port", 40000);
        assertEquals(4, AccountFormat.tunnelCandidates(Json.of("key", key, "candidates", Collections.nCopies(4, address))).size());
        for (Json tunnel : new Json[] {new Json(), Json.of("key", key), Json.of("key", key, "candidates", new ArrayList<>()),
                Json.of("key", "01", "candidates", List.of(address)), Json.of("key", key, "candidates", Collections.nCopies(5, address)),
                Json.of("key", key, "candidates", List.of("198.51.100.9")), Json.of("key", key, "candidates", List.of(Json.of("port", 40000))),
                Json.of("key", key, "candidates", List.of(address, Json.of("ip", "198.51.100.9", "port", 65536)))}) {
            assertThrows(Refusal.class, () -> AccountFormat.tunnelCandidates(tunnel));
        }
        assertThrows(Refusal.class, () -> AccountFormat.tunnelKeys(raw(key), new byte[32], raw(key), raw(key))); // a key of low order
    }

    @Test
    public void names_areMadeToFit() {
        assertEquals("Ana's PC", AccountFormat.fitName("Ana\u202e\n's PC "));
        assertEquals(64, AccountFormat.fitName("\u00e9".repeat(70)).getBytes(StandardCharsets.UTF_8).length);
        assertEquals("\ufffd\ud83d\ude00", AccountFormat.fitName("\ud800\ud83d\ude00"));
        assertEquals("?", AccountFormat.fitName("\n"));
    }

    @Test
    public void keysOfTheWrongSize_areRefusedByTheNativeCode() {
        byte[] small = new byte[31];

        assertTrue(AccountCrypto.publicKey(true, small) == null && AccountCrypto.publicKey(false, new byte[33]) == null);
        assertTrue(AccountCrypto.agree(new byte[32], small) == null && AccountCrypto.agree(small, new byte[32]) == null);
        assertTrue(AccountCrypto.agree(raw("01".repeat(32)), new byte[32]) == null); // a key of low order
        assertTrue(AccountCrypto.sign(small, small) == null);
        assertTrue(!AccountCrypto.verify(small, new byte[64], small) && !AccountCrypto.verify(new byte[32], small, small));
        assertTrue(!AccountCrypto.isCertificate(new byte[0]) && !AccountCrypto.isCertificate(small));
    }
}
