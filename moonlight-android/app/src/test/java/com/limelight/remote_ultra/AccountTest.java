package com.limelight.remote_ultra;

import static com.limelight.remote_ultra.AccountFormat.hex;
import static com.limelight.remote_ultra.AccountFormat.raw;
import static com.limelight.remote_ultra.AccountFormat.readList;
import static com.limelight.remote_ultra.AccountFormat.versionOf;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import com.limelight.LimeLog;
import com.limelight.remote_ultra.Account.Device;
import com.limelight.remote_ultra.Account.Notice;
import com.limelight.remote_ultra.Account.Question;
import com.limelight.remote_ultra.AccountFormat.Address;
import com.limelight.remote_ultra.AccountFormat.JoinKeys;
import com.limelight.remote_ultra.AccountFormat.JoinStep;
import com.limelight.remote_ultra.AccountFormat.JoinTyped;
import com.limelight.remote_ultra.AccountFormat.Refusal;
import com.limelight.remote_ultra.AccountFormat.Signed;

import org.junit.Test;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Set;
import java.util.Locale;
import java.util.TreeSet;
import java.util.function.Consumer;
import java.util.logging.Handler;
import java.util.logging.LogRecord;
import java.util.logging.Logger;

/** The account of a client against small hosts and a mailbox in this process, both also hostile. */
public class AccountTest {
    private static final String OTHER_WORDS = "river candy oxygen salute jungle";
    private static final String UNUSED_CODE = "7KQM-4XWT-9RBC-2HNP-VD5E";

    private final FakeMailbox mailbox = new FakeMailbox();
    private boolean internet = true;

    /** Certificates of the vectors, by the name of their device. */
    static String certificateOf(String name) {
        Json lists = AccountVectors.read("list").object("lists");
        for (String list : new String[] {"V6", "V6B"}) {
            for (Json device : AccountFormat.devicesOf(readList(AccountVectors.utf8(lists, list)))) {
                if (device.text("name").equals(name)) {
                    return device.text("certificate");
                }
            }
        }
        throw new IllegalArgumentException(name);
    }

    private static final class MemoryStore implements Account.Store {
        byte[] bytes;
        boolean fails;

        @Override
        public byte[] read() {
            return bytes == null ? null : bytes.clone();
        }

        @Override
        public void write(byte[] newer) throws IOException {
            if (fails) {
                throw new IOException("full");
            }
            bytes = newer.clone();
        }

        @Override
        public void erase() {
            bytes = null;
        }
    }

    private record Added(String certificate, String name, List<Address> addresses) {}

    private static final class Offer implements Account.Offer {
        final Account.TunnelListener listener;
        byte[] send, receive;
        List<Address> peer;
        boolean cancelled;

        Offer(Account.TunnelListener listener) {
            this.listener = listener;
        }

        @Override
        public List<Address> candidates() {
            return List.of(new Address("203.0.113.7", 51234));
        }

        @Override
        public int[] ports() {
            return new int[] {1, 2, 3, 4, 5, 6};
        }

        @Override
        public void start(byte[] send, byte[] receive, List<Address> peer) {
            this.send = send;
            this.receive = receive;
            this.peer = peer;
        }

        @Override
        public void cancel() {
            cancelled = true;
            listener.ended();
        }
    }

    /** A client with its own storage. */
    private final class Client implements Account.Listener {
        final String name;
        final MemoryStore store;
        final Account account;
        final List<Added> added = new ArrayList<>();
        Boolean pins = true; // whether the computers' certificates are the ones known
        String words = "", code = ""; // of the last sheet
        boolean answersSheet = true, keepsWords = true;
        boolean offline = true; // whether no known address of a computer answers
        boolean stun = true; // whether its server answers
        final List<Offer> offers = new ArrayList<>();
        Consumer<Offer> onOffer = offer -> {};
        int tunnelsClosed;
        int removed;
        private String finished;
        private Account.Sheet seen;

        Client(String name) {
            this(name, new MemoryStore(), mailbox);
        }

        Client(String name, MemoryStore store, Account.Mailbox mailbox) {
            this.name = name;
            this.store = store;
            FakeMailbox.Loop loop = AccountTest.this.mailbox.loop;
            account = new Account(new Account.Config(mailbox, () -> AccountFormat.readBase64(certificateOf(name), 2048), name, () -> false, () -> internet,
                    new Account.Hosts() {
                        @Override
                        public void add(byte[] certificate, String host, List<Address> addresses, Consumer<Boolean> pinned) {
                            added.add(new Added(AccountFormat.base64(certificate), host, addresses));
                            loop.post(() -> pinned.accept(pins), 0);
                        }

                        @Override
                        public boolean isMissed(byte[] certificate) {
                            return offline;
                        }

                        @Override
                        public boolean tunnel(byte[] certificate, Account.TunnelListener listener) {
                            if (offline) {
                                Offer offer = new Offer(listener);
                                offers.add(offer);
                                loop.post(stun ? () -> listener.ready(offer) : listener::ended, 0);
                                onOffer.accept(offer);
                            }
                            return offline;
                        }

                        @Override
                        public void closeTunnels() {
                            tunnelsClosed++;
                        }
                    }, store, () -> loop.nowMs / 1000, () -> loop.nowMs / 1000, loop));
            account.listen(this);
        }

        /** The app starts again. */
        Client again() {
            Client again = new Client(name, store, mailbox);
            again.words = words;
            again.code = code;
            return again;
        }

        @Override
        public void changed() {
            Account.Sheet sheet = account.sheet();
            if (sheet != null && sheet != seen) {
                words = sheet.words().isEmpty() ? words : sheet.words();
                code = sheet.recoveryCode();
                seen = sheet;
                if (answersSheet) {
                    account.confirmWords(keepsWords);
                }
            }
        }

        @Override
        public void finished(String code) {
            finished = code;
        }

        @Override
        public void removed() {
            removed++;
        }

        /** The code that a method ended with. */
        String run(Consumer<Account> method) {
            finished = "not finished";
            method.accept(account);
            mailbox.loop.settle();
            return finished;
        }

        void runs(Consumer<Account> method) {
            assertEquals("", run(method));
        }

        Json saved() {
            return Json.parse(store.bytes);
        }

        byte[] list() {
            return AccountFormat.readSigned(saved()).list();
        }

        String key() {
            return hex(AccountFormat.publicOf(raw(saved().text("device"))));
        }

        /** A minute later. */
        void refresh() {
            mailbox.loop.advance(60);
            account.refresh();
            mailbox.loop.settle();
        }

        Device device(String name) {
            for (Device device : account.devices()) {
                if (device.name().equals(name)) {
                    return device;
                }
            }
            return null;
        }

        String showCode() {
            runs(Account::showCode);
            assertEquals("code", account.join().state);
            return account.join().code;
        }
    }

    /** A device that joins with a code, by hand. */
    private final class Joiner {
        final JoinTyped session;
        final JoinKeys keys;

        Joiner(String code, FakeMailbox.Host host) {
            byte[] nonce = AccountCrypto.random(32);
            session = new JoinTyped(AccountFormat.normalizeCode(code, 20), Json.of("type", "join", "id", hex(AccountCrypto.random(16)),
                    "commit", AccountFormat.joinCommit(nonce), "device", host.entry()).write(), nonce, host.device);
            keys = AccountFormat.joinKeys(session.code);
        }

        JoinStep join() {
            return send(session.join);
        }

        JoinStep open() {
            return send(Json.of("type", "open", "id", Json.parse(session.join).text("id"), "nonce", hex(session.nonce)).write());
        }

        private JoinStep send(byte[] text) {
            JoinStep[] step = new JoinStep[1];
            mailbox.post(AccountFormat.topicOf(keys.listen()), AccountFormat.sealShared(AccountFormat.JOIN, keys.request(), text), (status, body) -> {
                try {
                    step[0] = status == 200 ? session.receive(body) : new JoinStep("status " + status);
                } catch (Refusal refusal) {
                    step[0] = new JoinStep(refusal.code);
                }
            });
            mailbox.loop.settle();
            return step[0];
        }
    }

    private Client create(String name) {
        Client client = new Client(name);
        client.runs(Account::create);
        return client;
    }

    private FakeMailbox.Host host(String name) {
        return mailbox.new Host(name, certificateOf(name));
    }

    /** Puts a computer into the list of the client, by hand. */
    private void join(Client client, FakeMailbox.Host host) {
        Joiner joiner = new Joiner(client.showCode(), host);
        assertEquals("waiting", joiner.join().code());
        assertEquals(joiner.open().check(), client.account.join().digits);
        client.runs(account -> account.approve(client.words));
        JoinStep joined = joiner.open();
        assertEquals("accepted", joined.code());
        host.take(joined.list());
        client.account.cancelJoin();
        host.setOnline(true);
    }

    private FakeMailbox.Host addHost(Client client, String name) {
        FakeMailbox.Host host = host(name);
        join(client, host);
        client.refresh();
        assertAgree(client, host);
        return host;
    }

    private Client addClient(Client trusted, String name) {
        Client added = new Client(name);
        String code = trusted.showCode();
        added.runs(account -> account.enterCode(code));
        mailbox.loop.advance(4);
        assertEquals("compare", added.account.join().state);
        assertEquals("compare", trusted.account.join().state);
        assertEquals(added.account.join().digits, trusted.account.join().digits);
        added.account.confirmDigits();
        trusted.runs(account -> account.approve(trusted.words));
        mailbox.loop.advance(4);
        assertEquals("member", added.account.state());
        assertEquals("joined", added.account.join().state);
        added.words = trusted.words;
        added.code = trusted.code;
        trusted.account.cancelJoin();
        added.account.cancelJoin();
        return added;
    }

    /** The host has the list of the client. */
    private static void assertAgree(Client client, FakeMailbox.Host... hosts) {
        for (FakeMailbox.Host host : hosts) {
            assertArrayEquals(client.list(), host.list);
        }
        assertEquals(Collections.emptyList(), client.account.unconfirmed());
        assertFalse(client.account.conflict());
    }

    private static String keyOf(byte[] list) {
        return readList(list).text("key");
    }

    private static String namesIn(byte[] list) {
        TreeSet<String> names = new TreeSet<>();
        for (Json device : AccountFormat.devicesOf(readList(list))) {
            names.add(device.text("name"));
        }
        return String.join(" ", names);
    }

    private static byte[] accountKeyOf(Client client) {
        return AccountFormat.accountKey(AccountFormat.normalizeWords(client.words), AccountFormat.readRecoveryCode(client.code));
    }

    private static Json withList(String code, Signed list) {
        return Json.of("code", code, "list", AccountFormat.base64(list.list()), "signature", hex(list.signature()));
    }

    /** Two clients that change the account at once, each reaching one of the computers. */
    private final class Fork {
        final Client laptop = create("laptop");
        final FakeMailbox.Host desk = addHost(laptop, "desk"), attic = addHost(laptop, "attic");
        final Client phone = addClient(laptop, "phone");

        Fork(Consumer<Fork> byLaptop, Consumer<Fork> byPhone) {
            assertAgree(phone, desk, attic);
            attic.setOnline(false);
            byLaptop.accept(this);
            attic.setOnline(true);
            desk.setOnline(false);
            byPhone.accept(this);
            desk.setOnline(true);
        }
    }

    private Fork bothChangeTheWords() {
        return new Fork(fork -> fork.laptop.runs(account -> account.changeWords(fork.laptop.words)),
                fork -> fork.phone.runs(account -> account.changeWords(fork.phone.words)));
    }

    // Without an account

    @Test
    public void withoutAMailbox_nothingHappens() {
        Client client = new Client("laptop", new MemoryStore(), null);

        assertFalse(client.account.available());
        for (Consumer<Account> method : Arrays.<Consumer<Account>>asList(Account::create, Account::showCode, account -> account.enterCode(UNUSED_CODE),
                account -> account.recover("", ""), account -> account.remove("", ""), account -> account.merge("", ""))) {
            assertEquals("unavailable", client.run(method));
        }
        client.account.refresh();
        client.account.hostUnreachable(new byte[1]);
        client.account.leave();
        client.account.cancelJoin();
        mailbox.loop.advance(600);
        assertNull(client.store.bytes);
        assertTrue(mailbox.seen.isEmpty());
    }

    @Test
    public void joiningAndRecovering_needTheInternet() {
        internet = false;
        Client client = new Client("laptop");

        assertEquals("internet_off", client.run(account -> account.enterCode(UNUSED_CODE)));
        assertEquals("internet_off", client.run(account -> account.recover("", "")));
        client.runs(Account::create); // tells nobody
        assertEquals("internet_off", client.run(Account::showCode));
        assertTrue(mailbox.seen.isEmpty());
    }

    // Creating and keeping it

    @Test
    public void createdAccount_isKept() {
        Client client = create("laptop");

        assertEquals("laptop", namesIn(client.list()));
        assertEquals(hex(AccountFormat.signerOf(accountKeyOf(client))), keyOf(client.list()));
        assertEquals("member", client.again().account.state());
        assertTrue(mailbox.seen.isEmpty()); // there is nobody to tell
        assertEquals("has_account", client.run(Account::create));
    }

    @Test
    public void accountThatCantBeSaved_isNotMade() {
        Client client = new Client("laptop");
        client.store.fails = true;

        assertEquals("not_saved", client.run(Account::create));

        assertEquals("none", client.account.state());
        assertNull(client.account.sheet());
        assertEquals("no_account", client.run(account -> account.changeWords(OTHER_WORDS)));
    }

    @Test
    public void savedAccountThatCantBeRead_isNotReplaced() {
        Client client = create("laptop");
        client.store.bytes = "x".getBytes(StandardCharsets.UTF_8);
        Client broken = client.again();

        assertEquals("damaged", broken.account.state());
        assertEquals("damaged", broken.run(Account::create)); // it could be the only seed
        broken.account.leave();
        assertEquals("none", broken.account.state());
        broken.runs(Account::create);
    }

    @Test
    public void sheet_comesBackUntilItIsConfirmed() {
        Client client = create("laptop");
        assertEquals(client.words, client.account.sheet().words());
        assertEquals(client.code, client.account.unsavedCode());
        assertFalse(new String(client.store.bytes, StandardCharsets.UTF_8).contains(client.words.split(" ")[0] + " "));

        Client again = client.again(); // after a crash
        assertNull(again.account.sheet());
        assertEquals(client.code, again.account.unsavedCode());
        again.account.confirmSheet();

        assertEquals("", again.account.unsavedCode());
        assertEquals("", again.again().account.unsavedCode());
        assertEquals("member", again.account.state());
    }

    @Test
    public void eachNewSheet_hasToBeConfirmed() {
        Client laptop = create("laptop");
        laptop.account.confirmSheet();
        assertNull(laptop.account.sheet());
        FakeMailbox.Host desk = addHost(laptop, "desk");
        assertEquals("", laptop.account.unsavedCode()); // the same sheet

        // With new words the person says so before they count
        laptop.runs(account -> account.changeWords(laptop.words));
        assertEquals("", laptop.account.unsavedCode());

        laptop.runs(account -> account.remove(desk.key(), laptop.words));
        assertEquals(laptop.code, laptop.account.unsavedCode());
        assertEquals("", laptop.account.sheet().words());
    }

    // Changing the words

    @Test
    public void wrongWords_changeNothing() {
        Client client = create("laptop");
        byte[] before = client.list();

        assertEquals("wrong_words", client.run(account -> account.changeWords(OTHER_WORDS)));
        assertEquals("bad_words", client.run(account -> account.changeWords("one two")));

        assertArrayEquals(before, client.list());
        assertEquals("bad_words", client.account.outcome());
    }

    @Test
    public void newWords_areUsedOnlyOnceThePersonHasThem() {
        Client client = create("laptop");
        byte[] before = client.list();
        String words = client.words, code = client.code;
        client.answersSheet = false;

        client.run(account -> account.changeWords(words));
        assertTrue(client.account.busy());
        assertNull(client.account.outcome());
        assertNotEquals(words, client.account.sheet().words());
        client.account.confirmSheet(); // too early: the change still waits
        assertEquals("busy", client.run(Account::showCode));
        assertEquals("cancelled", client.run(account -> account.confirmWords(false)));

        assertArrayEquals(before, client.list());
        assertFalse(client.account.busy());
        assertNull(client.account.sheet());
        assertEquals(code, client.account.unsavedCode()); // the only one that the old sheet can be saved from
    }

    @Test
    public void newWords_replaceTheKeyWithALink() {
        Client client = create("laptop");
        String before = keyOf(client.list()), words = client.words;

        client.runs(account -> account.changeWords(words));

        assertNotEquals(words, client.words);
        assertEquals(hex(AccountFormat.signerOf(accountKeyOf(client))), keyOf(client.list()));
        assertTrue(AccountFormat.leadsTo(readList(client.list()).objects("links"), before, keyOf(client.list())));
        assertEquals("wrong_words", client.run(account -> account.changeWords(words)));
    }

    @Test
    public void accountThatIsLeftWhileTheKeyIsMade_staysGone() {
        Client client = create("laptop");
        String words = client.words;

        assertEquals("no_account", client.run(account -> {
            account.changeWords(words);
            account.leave();
        }));
        assertEquals("none", client.account.state());
        assertNull(client.store.bytes);
        assertNull(client.account.sheet());

        assertEquals("no_account", client.run(account -> {
            account.create();
            account.leave();
        }));
        assertEquals("none", client.account.state());
        assertNull(client.store.bytes);
        client.runs(Account::create);
    }

    // Joining

    @Test
    public void computer_joinsAndIsFound() {
        Client client = create("laptop");
        FakeMailbox.Host host = host("desk");
        host.addresses = Arrays.asList(Json.of("ip", "127.0.0.1", "port", 47989), Json.of("ip", "192.0.2.7", "port", 47989),
                Json.of("ip", "host.example", "port", 47989));

        join(client, host);
        client.refresh();

        assertAgree(client, host);
        // No other address may be tried
        assertEquals(new Added(host.certificate, "desk", List.of(new Address("192.0.2.7", 47989))), client.added.get(client.added.size() - 1));
        assertFalse(client.device("desk").otherCertificate());
    }

    @Test
    public void computer_isBeingAddedUntilItAnswers() {
        Client client = create("laptop");
        FakeMailbox.Host host = host("desk");
        Joiner joiner = new Joiner(client.showCode(), host);
        joiner.join();
        joiner.open();
        client.runs(account -> account.approve(client.words));
        host.take(joiner.open().list());
        mailbox.loop.advance(10);
        assertEquals("approved", client.account.join().state);
        assertTrue(client.account.join().adding);
        assertTrue(client.added.isEmpty());

        host.setOnline(true);
        mailbox.loop.advance(5); // nobody opened the list again

        assertFalse(client.account.join().adding);
        assertEquals(1, client.added.size());
        assertAgree(client, host);
        mailbox.loop.advance(AccountFormat.APPROVED_SECONDS);
        assertEquals("", client.account.join().state);
    }

    @Test
    public void client_joinsAClientOnlyOnceThePersonCompared() {
        Client laptop = create("laptop");
        FakeMailbox.Host host = addHost(laptop, "desk");
        Client phone = new Client("phone");
        String code = laptop.showCode();

        phone.runs(account -> account.enterCode(code.toLowerCase(Locale.ROOT).replace("-", "")));
        assertEquals("joining", phone.run(Account::create));
        mailbox.loop.advance(4);
        assertEquals("phone", laptop.account.join().name);
        assertEquals("", laptop.account.join().code);
        laptop.runs(account -> account.approve(laptop.words));
        mailbox.loop.advance(10);
        assertEquals("none", phone.account.state()); // the list is there, but the person has not compared
        phone.account.confirmDigits();
        mailbox.loop.settle();

        assertEquals("member", phone.account.state());
        assertEquals(1, phone.added.size());
        assertArrayEquals(laptop.list(), phone.list());
        assertAgree(laptop, host);
        assertAgree(phone, host);
    }

    @Test
    public void secondDevice_spendsTheCode() {
        for (boolean approved : new boolean[] {false, true}) {
            Client client = create("laptop");
            String code = client.showCode();
            Joiner first = new Joiner(code, host("desk")), second = new Joiner(code, host("attic")); // somebody saw the code
            first.join();
            first.open();
            if (approved) {
                client.runs(account -> account.approve(client.words));
            }
            byte[] before = client.list();

            assertEquals("ended", second.join().code());

            assertEquals("failed", client.account.join().state);
            assertEquals(approved ? "check_device" : "interrupted", client.account.join().reason);
            assertEquals("join_ended", client.run(account -> account.approve(client.words)));
            assertEquals("ended", first.open().code());
            assertArrayEquals(before, client.list());
            assertEquals(approved ? List.of(new Notice("used_code", "desk", "host")) : List.of(), client.again().account.notices());
        }
    }

    @Test
    public void code_endsAfterTenMinutes() {
        Client client = create("laptop");
        Joiner joiner = new Joiner(client.showCode(), host("desk"));
        joiner.join();
        joiner.open();

        mailbox.loop.advance(AccountFormat.JOIN_SECONDS);

        assertEquals("expired", client.account.join().reason);
        assertEquals("join_ended", client.run(account -> account.approve(client.words)));
        assertEquals("laptop", namesIn(client.list()));
        assertEquals("ended", joiner.open().code());
        mailbox.loop.advance(AccountFormat.APPROVED_SECONDS);
        assertEquals("status 404", joiner.open().code());
    }

    @Test
    public void joinThatEndsWhileTheKeyIsMade_signsNothing() {
        Client client = create("laptop");
        Joiner joiner = new Joiner(client.showCode(), host("desk"));
        joiner.join();
        joiner.open();

        assertEquals("join_ended", client.run(account -> {
            account.approve(client.words);
            account.cancelJoin();
        }));

        assertEquals("laptop", namesIn(client.list()));
    }

    @Test
    public void joiner_cantTakeThePlaceOfThisDevice() {
        Client client = create("laptop");
        Joiner joiner = new Joiner(client.showCode(), mailbox.new Host("desk", certificateOf("laptop")));
        joiner.join();
        joiner.open();
        assertEquals("laptop", client.account.join().replaces);

        assertEquals("this_device", client.run(account -> account.approve(client.words)));

        assertEquals("laptop", namesIn(client.list()));
    }

    @Test
    public void computerThatJoinsAgain_replacesItsOldEntry() {
        Client client = create("laptop");
        FakeMailbox.Host old = addHost(client, "desk");
        String key = keyOf(client.list());

        FakeMailbox.Host again = addHost(client, "desk");

        assertEquals("desk laptop", namesIn(client.list()));
        assertEquals(key, keyOf(client.list()));
        assertTrue(AccountFormat.keysOf(readList(client.list()), "removed").contains(old.key()));
        assertAgree(client, again);
    }

    @Test
    public void wrongCode_findsNobody() {
        Client client = new Client("laptop");

        assertEquals("bad_code", client.run(account -> account.enterCode(UNUSED_CODE.substring(1))));
        client.runs(account -> account.enterCode(UNUSED_CODE));
        mailbox.loop.advance(4);

        assertEquals("nobody", client.account.join().reason);
        assertEquals(3, mailbox.seen.size());
        mailbox.loop.advance(60);
        assertEquals(3, mailbox.seen.size());
    }

    @Test
    public void answerOfSomebodyElse_endsTheJoin() {
        Client client = new Client("laptop");
        JoinKeys keys = AccountFormat.joinKeys(AccountFormat.normalizeCode(UNUSED_CODE, 20));
        mailbox.join(AccountFormat.topicOf(keys.listen()), envelope -> { // another nonce each time
            Json message = Json.parse(AccountFormat.openShared(AccountFormat.JOIN, keys.request(), envelope));
            return AccountFormat.sealShared(AccountFormat.JOIN, keys.answer(), Json.of("reply_to", message.text("id"), "code", "waiting",
                    "nonce", hex(AccountCrypto.random(32)), "account", hex(AccountCrypto.random(32))).write());
        });

        client.runs(account -> account.enterCode(UNUSED_CODE));
        mailbox.loop.advance(4);

        assertEquals("interrupted", client.account.join().reason);
        assertEquals("none", client.account.state());
    }

    @Test
    public void code_saysThatNoComputerAnswered() {
        Client laptop = create("laptop");
        laptop.showCode();
        assertFalse(laptop.account.join().unreached); // there is none
        laptop.account.cancelJoin();
        FakeMailbox.Host desk = addHost(laptop, "desk");
        laptop.showCode();
        assertFalse(laptop.account.join().unreached);
        laptop.account.cancelJoin();
        desk.setOnline(false);

        laptop.showCode();

        assertTrue(laptop.account.join().unreached);
    }

    // Removing

    @Test
    public void removedClient_isOut() {
        Client laptop = create("laptop");
        FakeMailbox.Host host = addHost(laptop, "desk");
        Client phone = addClient(laptop, "phone");
        String oldKey = keyOf(laptop.list()), oldCode = laptop.code;

        laptop.runs(account -> account.remove(phone.key(), laptop.words));

        assertAgree(laptop, host);
        assertEquals("desk laptop", namesIn(host.list));
        assertNotEquals(oldKey, keyOf(host.list));
        assertNotEquals(oldCode, laptop.code);
        assertEquals(hex(AccountFormat.signerOf(accountKeyOf(laptop))), keyOf(host.list));
        assertArrayEquals(AccountFormat.recoveryKey(AccountFormat.readRecoveryCode(laptop.code)),
                AccountFormat.recoveryOf(AccountFormat.deviceOf(readList(host.list), host.key()), host.device));
        // It can't change anything any more, and learns nothing
        byte[] before = phone.list();
        for (Consumer<Account> method : Arrays.<Consumer<Account>>asList(account -> account.remove(laptop.key(), phone.words),
                account -> account.changeWords(phone.words), Account::showCode, account -> account.merge(phone.words, ""))) {
            assertEquals("maybe_removed", phone.run(method));
        }
        assertEquals("", phone.account.join().state);
        assertArrayEquals(before, phone.list());
        assertAgree(laptop, host);
    }

    @Test
    public void hostThatForgotThisDevice_doesntEraseTheAccount() {
        Client laptop = create("laptop");
        FakeMailbox.Host desk = addHost(laptop, "desk"), attic = addHost(laptop, "attic");
        attic.setOnline(false);
        desk.instead = request -> Json.of("code", "unknown_sender");

        laptop.refresh();
        assertEquals("maybe_removed", laptop.account.state());
        assertEquals("desk", laptop.account.doubtedBy());
        assertEquals(0, laptop.removed);

        // Another computer has our list, with this device
        attic.setOnline(true);
        laptop.refresh();
        assertEquals("member", laptop.account.state());
        laptop.runs(account -> account.remove(desk.key(), laptop.words)); // so a bad one can be removed
    }

    @Test
    public void hostThatDoesntKnowThisDeviceYet_isNoSign() {
        Client laptop = create("laptop");
        FakeMailbox.Host desk = addHost(laptop, "desk");
        desk.setOnline(false);
        Client phone = addClient(laptop, "phone");
        desk.instead = request -> Json.of("code", "unknown_sender");
        desk.setOnline(true);

        phone.refresh();

        assertEquals("unknown_sender", phone.device("desk").code());
        assertEquals("member", phone.account.state());
    }

    private static final Notice REMOVED = new Notice("removed", "", "");

    /** No host of ours sends a list to a device that isn't in it, but one may. */
    private Client removedPhone(boolean diskIsFull) {
        Client laptop = create("laptop");
        FakeMailbox.Host host = addHost(laptop, "desk");
        Client phone = addClient(laptop, "phone");
        laptop.runs(account -> account.remove(phone.key(), laptop.words));
        host.instead = request -> {
            Json answer = withList("ring_ok", new Signed(host.list, host.signature));
            answer.put("list_version", 99);
            return answer;
        };
        phone.store.fails = diskIsFull;
        phone.refresh();
        assertEquals(1, phone.removed);
        assertEquals("none", phone.account.state());
        return phone;
    }

    @Test
    public void account_isErasedWhenThisDeviceWasRemoved() {
        assertEquals(Set.of("notices"), removedPhone(false).saved().keySet()); // no key is left
    }

    @Test
    public void removal_isToldUntilThePersonHasReadIt() {
        Client phone = removedPhone(false).again();
        assertEquals("none", phone.account.state());
        assertEquals(List.of(REMOVED), phone.account.notices());

        phone.account.noticed(REMOVED);

        assertTrue(phone.account.notices().isEmpty());
        assertNull(phone.store.bytes);
        assertEquals("none", phone.again().account.state());
    }

    @Test
    public void removalThatNobodyRead_isStillToldInANewAccount() {
        Client phone = removedPhone(false).again();

        phone.runs(Account::create);

        assertEquals(List.of(REMOVED), phone.again().account.notices());
        assertEquals("member", phone.again().account.state());
    }

    @Test
    public void removalWithAFullDisk_stillErasesTheKeys() {
        Client phone = removedPhone(true);

        assertNull(phone.store.bytes);
        assertEquals(List.of(REMOVED), phone.account.notices());
    }

    @Test
    public void accountThatThePersonLeft_leavesNoNotice() {
        Client client = create("laptop");

        client.account.leave();

        assertNull(client.store.bytes);
        assertTrue(client.account.notices().isEmpty());
    }

    @Test
    public void everyClient_tellsAComputerThatWasRemoved() {
        Client laptop = create("laptop");
        FakeMailbox.Host desk = addHost(laptop, "desk"), attic = addHost(laptop, "attic");
        Client phone = addClient(laptop, "phone");
        assertAgree(phone, desk, attic);
        attic.setOnline(false);
        laptop.runs(account -> account.remove(attic.key(), laptop.words));

        phone.refresh();
        assertArrayEquals(laptop.list(), phone.list());
        assertTrue(phone.account.unconfirmed().isEmpty()); // the other device shows the notice
        attic.setOnline(true);
        phone.refresh();

        assertArrayEquals(phone.list(), attic.list);
        assertTrue(phone.saved().list("leaving").isEmpty());
    }

    @Test
    public void hostThatWasOffline_isToldLater() {
        Client laptop = create("laptop");
        FakeMailbox.Host desk = addHost(laptop, "desk"), attic = addHost(laptop, "attic");
        attic.setOnline(false);

        laptop.runs(account -> account.remove(attic.key(), laptop.words));
        laptop.runs(account -> account.changeWords(laptop.words));

        assertEquals(List.of(new Account.Unconfirmed(attic.key(), "attic", true, "offline")), laptop.account.unconfirmed());
        attic.setOnline(true);
        laptop.refresh();
        assertAgree(laptop, desk, attic); // so it knows that it is out
    }

    @Test
    public void dismissedComputer_isStillTold() {
        Client laptop = create("laptop");
        FakeMailbox.Host attic = addHost(laptop, "attic");
        laptop.account.dismiss(attic.key()); // only a removed one
        attic.setOnline(false);
        laptop.runs(account -> account.remove(attic.key(), laptop.words));
        assertEquals(1, laptop.account.unconfirmed().size());

        laptop.account.dismiss(attic.key());

        assertTrue(laptop.account.unconfirmed().isEmpty());
        laptop.runs(account -> account.changeWords(laptop.words));
        Client again = laptop.again();
        assertTrue(again.account.unconfirmed().isEmpty()); // also after another change
        attic.setOnline(true);
        again.refresh();
        assertArrayEquals(again.list(), attic.list);
        assertTrue(again.saved().list("leaving").isEmpty());
    }

    // What the hosts say

    @Test
    public void addedDevice_isToldUntilThePersonHasReadIt() {
        Client laptop = create("laptop");
        addHost(laptop, "desk");
        Client phone = addClient(laptop, "phone");
        assertTrue(phone.account.notices().isEmpty());
        join(laptop, host("attic"));
        phone.refresh();

        Notice notice = new Notice("added", "attic", "host");
        Client again = phone.again();
        assertEquals(List.of(notice), again.account.notices());
        again.account.noticed(notice);

        assertTrue(again.account.notices().isEmpty());
        assertTrue(again.again().account.notices().isEmpty());
    }

    @Test
    public void anotherDevicesSheet_replacesTheUnsavedOne() {
        Client laptop = create("laptop");
        addHost(laptop, "desk");
        Client phone = addClient(laptop, "phone");
        assertNotEquals("", laptop.account.unsavedCode());
        assertEquals("", phone.account.unsavedCode());

        phone.runs(account -> account.changeWords(phone.words));
        laptop.refresh();

        assertArrayEquals(phone.list(), laptop.list());
        assertEquals("", laptop.account.unsavedCode());
        assertNull(laptop.account.sheet());
    }

    @Test
    public void computerThatRefuses_isNotUpToDate() {
        Client client = create("laptop");
        FakeMailbox.Host desk = addHost(client, "desk");
        for (String code : new String[] {"newer_format", "version_limit", "unknown_sender"}) {
            assertTrue(client.device("desk").confirmed());
            desk.instead = request -> Json.of("code", code);
            client.refresh();
            assertEquals(code, client.device("desk").code());
            assertFalse(client.device("desk").confirmed());
            assertEquals(1, client.account.unconfirmed().size());

            // Silence is no confirmation, and neither is a restart
            desk.setOnline(false);
            client.refresh();
            assertEquals("offline", client.device("desk").code());
            assertFalse(client.device("desk").confirmed());
            assertEquals(1, client.again().account.unconfirmed().size());

            desk.instead = null;
            desk.setOnline(true);
            client.refresh();
            assertTrue(client.account.unconfirmed().isEmpty());
        }
    }

    @Test
    public void wrongClock_getsOneMoreTry() {
        Client client = create("laptop");
        FakeMailbox.Host host = addHost(client, "desk");
        client.added.clear();
        host.clockIsAhead = 7200;
        client.refresh();
        assertEquals(1, client.added.size());

        host.received.clear();
        host.instead = request -> Json.of("code", "clock", "now", 5);
        client.refresh();
        assertEquals("clock", client.device("desk").code());
        assertEquals(2, host.received.size());
    }

    @Test
    public void computerWithAnotherCertificate_isShown() {
        Client client = create("laptop");
        client.pins = false;
        addHost(client, "desk");
        assertTrue(client.device("desk").otherCertificate());

        client.pins = null; // not known now
        client.refresh();
        assertTrue(client.device("desk").otherCertificate());

        client.pins = true;
        client.refresh();
        assertFalse(client.device("desk").otherCertificate());
    }

    @Test
    public void unreachableComputer_isAskedOnceAMinute() {
        Client client = create("laptop");
        FakeMailbox.Host host = addHost(client, "desk");
        byte[] certificate = AccountFormat.readBase64(host.certificate, 2048);
        mailbox.loop.advance(60);
        host.received.clear();
        client.added.clear();

        client.account.hostUnreachable(certificate);
        client.account.hostUnreachable(certificate);
        client.account.hostUnreachable(new byte[0]);
        mailbox.loop.settle();

        assertEquals(1, client.added.size());
        assertEquals(List.of("ring"), host.received);
    }

    /** The seconds at which the mailbox got a question, from the moment that a computer is found offline. */
    private List<Long> ringsWithin(Client client, FakeMailbox.Host host, int seconds) {
        List<Long> times = new ArrayList<>();
        int before = mailbox.seen.size();
        client.account.hostUnreachable(AccountFormat.readBase64(host.certificate, 2048));
        for (long second = 0; second <= seconds; second++) {
            mailbox.loop.advance(second == 0 ? 0 : 1);
            for (; before < mailbox.seen.size(); before++) {
                times.add(second);
            }
        }
        return times;
    }

    private FakeMailbox.Host quietHost(Client client) {
        FakeMailbox.Host host = addHost(client, "desk");
        mailbox.loop.advance(60);
        host.received.clear();
        client.added.clear();
        return host;
    }

    @Test
    public void ringWithoutInternet_isRepeatedUntilItIsBack() {
        Client client = create("laptop");
        FakeMailbox.Host host = quietHost(client);
        mailbox.refusal = Account.Mailbox.UNSENT;
        mailbox.loop.post(() -> mailbox.refusal = 0, 40_000);

        assertEquals(List.of(0L, 5L, 15L, 35L, 75L), ringsWithin(client, host, 1000));
        assertEquals(List.of("ring"), host.received);
        assertEquals(1, client.added.size());
    }

    private void assertRefusedRingWaitsLonger(int status) {
        Client client = create("laptop");
        FakeMailbox.Host host = quietHost(client);
        mailbox.refusal = status;

        assertEquals(List.of(0L, 5L, 15L, 35L, 75L, 155L, 315L, 615L, 915L), ringsWithin(client, host, 1000));
    }

    @Test
    public void ringForAnAbsentHost_waitsLongerEachTime() {
        assertRefusedRingWaitsLonger(404);
    }

    @Test
    public void ringOverTheLimit_waitsLongerEachTime() {
        assertRefusedRingWaitsLonger(429);
    }

    @Test
    public void ringWithoutAnyAnswer_isRepeatedTwice() {
        Client client = create("laptop");
        FakeMailbox.Host host = quietHost(client);
        mailbox.cut = true;

        assertEquals(List.of(0L, 10L, 70L), ringsWithin(client, host, 1000));
    }

    @Test
    public void ringThatTheHostDoesNotAnswer_isNotRepeated() {
        Client client = create("laptop");
        FakeMailbox.Host host = quietHost(client);
        mailbox.refusal = 504;

        assertEquals(List.of(0L), ringsWithin(client, host, 1000));
    }

    @Test
    public void failedRing_isRepeatedOnlyWhileTheComputerIsMissed() {
        Client client = create("laptop");
        FakeMailbox.Host host = quietHost(client);
        mailbox.refusal = Account.Mailbox.UNSENT;
        client.offline = false;

        assertEquals(List.of(0L), ringsWithin(client, host, 30));

        client.offline = true; // the poll finds out after the ring failed
        assertEquals(List.of(0L, 10L), ringsWithin(client, host, 20));
    }

    @Test
    public void reopenedList_repeatsTheRingThatFailed() {
        Client client = create("laptop");
        FakeMailbox.Host host = quietHost(client);
        mailbox.refusal = Account.Mailbox.UNSENT;
        client.offline = false;
        client.refresh();
        mailbox.loop.advance(10);
        mailbox.refusal = 0;
        client.offline = true;

        client.refresh();

        assertEquals(List.of("ring"), host.received);
    }

    // Tunnels

    private final byte[] tunnelKey = raw("02".repeat(32));

    private FakeMailbox.Host hostWithTunnels(Client client) {
        FakeMailbox.Host host = addHost(client, "desk");
        host.tunnel = Json.of("key", hex(AccountFormat.publicOf(tunnelKey)), "candidates", List.of(Json.of("ip", "198.51.100.9", "port", 40000)));
        mailbox.loop.advance(60);
        return host;
    }

    private void addressesFail(Client client, FakeMailbox.Host host) {
        client.account.addressesFailed(AccountFormat.readBase64(host.certificate, 2048));
        mailbox.loop.settle();
    }

    @Test
    public void computerThatNoAddressReaches_getsATunnel() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        assertTrue(client.offers.isEmpty()); // its address is being tried

        addressesFail(client, host);

        Offer offer = client.offers.get(0);
        assertEquals(1, client.offers.size());
        assertEquals(List.of(new Address("198.51.100.9", 40000)), offer.peer);
        Json asked = host.tunnelsAsked.get(0);
        assertEquals(6, asked.object("ports").number("audio", 0));
        byte[] context = AccountCrypto.join(raw(asked.text("key")), AccountFormat.publicOf(tunnelKey), raw(client.key()), raw(host.key()));
        byte[] secret = AccountCrypto.agree(tunnelKey, raw(asked.text("key")));
        assertArrayEquals(AccountCrypto.derive(secret, "tunnel-client", context), offer.send);
        assertArrayEquals(AccountCrypto.derive(secret, "tunnel-host", context), offer.receive);
        assertFalse(offer.cancelled);
    }

    @Test
    public void computerWithoutAddresses_getsATunnel() {
        Client client = create("laptop");
        hostWithTunnels(client).addresses = List.of();

        client.refresh();

        assertEquals(1, client.offers.size());
    }

    @Test
    public void computerThatIsNotYetKnownToBeOffline_getsATunnelOnceItIs() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.offline = false;
        client.refresh();
        addressesFail(client, host);
        assertTrue(client.offers.isEmpty());

        client.offline = true;
        client.account.hostUnreachable(AccountFormat.readBase64(host.certificate, 2048));
        mailbox.loop.settle();

        assertEquals(1, client.offers.size());
    }

    /** Seconds from the first attempt to each. */
    private List<Long> attemptsWithin(Client client, Consumer<Offer> each) {
        List<Long> times = new ArrayList<>();
        long start = mailbox.loop.nowMs;
        client.onOffer = offer -> {
            times.add((mailbox.loop.nowMs - start) / 1000);
            each.accept(offer);
        };
        return times;
    }

    @Test
    public void tunnelThatFails_isTriedOnceMoreAfterAMinute() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        List<Long> times = attemptsWithin(client, offer -> mailbox.loop.post(offer.listener::ended, 10_000));
        addressesFail(client, host);
        mailbox.loop.advance(5);
        addressesFail(client, host); // while it runs
        mailbox.loop.advance(10);
        addressesFail(client, host); // while the next one waits
        mailbox.loop.advance(900);

        assertEquals(List.of(0L, 60L), times);
        assertEquals(2, host.tunnelsAsked.size());

        addressesFail(client, host); // something new
        assertEquals(3, times.size());
    }

    @Test
    public void attemptThatDoesntReachTheHost_isRepeatedSoonerAndSlowsDown() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        client.stun = false;
        List<Long> times = attemptsWithin(client, offer -> {});
        addressesFail(client, host);
        mailbox.loop.advance(1000);

        assertEquals(List.of(0L, 5L, 15L, 35L, 75L, 155L, 315L, 615L, 915L), times);
        assertTrue(host.tunnelsAsked.isEmpty());

        client.stun = true;
        mailbox.loop.advance(300);
        assertEquals(1, host.tunnelsAsked.size());
    }

    @Test
    public void hostThatIsNotAtTheMailbox_spendsNoMinute() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        host.setOnline(false);
        List<Long> times = attemptsWithin(client, offer -> {});
        addressesFail(client, host);
        host.setOnline(true);
        mailbox.loop.advance(5);

        assertEquals(List.of(0L, 5L), times);
        assertEquals(1, host.tunnelsAsked.size());
    }

    @Test
    public void hostThatGivesNoAnswer_mayHaveBeenReached() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        mailbox.onAnswer = answer -> null;
        List<Long> times = attemptsWithin(client, offer -> {});
        addressesFail(client, host);
        mailbox.loop.advance(900);

        assertEquals(List.of(0L, 60L), times);
    }

    @Test
    public void connectionLostAfterTheRing_givesOneMoreTryAfterTenSeconds() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        mailbox.cut = true;
        List<Long> times = attemptsWithin(client, offer -> {});
        addressesFail(client, host);
        mailbox.loop.advance(900);
        assertEquals(List.of(0L, 10L, 70L), times);

        host.tunnel = null;
        mailbox.cut = false;
        addressesFail(client, host); // answered: clear again
        mailbox.cut = true;
        mailbox.loop.advance(300);
        assertEquals(List.of(0L, 10L, 70L, 900L, 960L, 970L), times);
    }

    @Test
    public void connectionLostOnce_doesntCostTheMinute() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        mailbox.cut = true;
        addressesFail(client, host);
        mailbox.cut = false;
        mailbox.loop.advance(10);

        assertEquals(1, host.tunnelsAsked.size());
        assertEquals(List.of(new Address("198.51.100.9", 40000)), client.offers.get(1).peer);
    }

    @Test
    public void tunnelThatOpened_endsTheWait() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        addressesFail(client, host);
        client.offers.get(0).listener.opened();
        mailbox.loop.advance(10);

        addressesFail(client, host); // it is lost

        assertEquals(2, client.offers.size());
    }

    @Test
    public void tunnelThatOpensAndEndsAtOnce_waitsForTheMinute() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        List<Long> times = attemptsWithin(client, offer -> {
            mailbox.loop.post(offer.listener::opened, 1000);
            mailbox.loop.post(offer.listener::ended, 2000);
        });
        addressesFail(client, host);
        mailbox.loop.advance(130);

        assertEquals(List.of(0L, 60L, 120L), times);
    }

    @Test
    public void listThatIsOpenedAgain_goesOnWithWhatTheBackgroundEnded() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        client.stun = false;
        addressesFail(client, host);
        client.offline = false; // or not on screen
        mailbox.loop.advance(20);
        assertEquals(1, client.offers.size());

        client.offline = true;
        client.account.refresh();
        assertEquals(2, client.offers.size());
    }

    @Test
    public void withoutTheInternet_noTunnelIsTried() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        client.refresh();
        internet = false;

        addressesFail(client, host);

        assertTrue(client.offers.isEmpty());
    }

    @Test
    public void hostWithoutTunnels_endsTheOffer() {
        Client client = create("laptop");
        FakeMailbox.Host host = hostWithTunnels(client);
        host.tunnel = null; // as an older one
        client.refresh();
        addressesFail(client, host);

        assertTrue(client.offers.get(0).cancelled);
        assertNull(client.offers.get(0).send);
    }

    @Test
    public void accountThatEnds_closesItsTunnels() {
        Client client = create("laptop");
        hostWithTunnels(client);
        assertEquals(0, client.tunnelsClosed);

        client.account.leave();

        assertEquals(1, client.tunnelsClosed);
    }

    // Hostile ones

    @Test
    public void hostileMailbox_gainsNothing() {
        for (String trick : new String[] {"drops", "cuts", "changes", "reflects", "repeats an old answer", "answers with nothing", "answers too much"}) {
            Client client = create("laptop");
            byte[][] old = new byte[1][];
            mailbox.onAnswer = answer -> old[0] = answer;
            addHost(client, "desk");
            byte[] before = client.list();
            client.added.clear();
            mailbox.onAnswer = answer -> switch (trick) {
                case "drops" -> null;
                case "cuts" -> Arrays.copyOf(answer, answer.length - 1);
                case "changes" -> {
                    byte[] changed = answer.clone();
                    changed[70] ^= 1;
                    yield changed;
                }
                case "reflects" -> mailbox.seen.get(mailbox.seen.size() - 1);
                case "repeats an old answer" -> old[0];
                case "answers with nothing" -> new byte[0];
                default -> Arrays.copyOf(answer, AccountFormat.MAX_ENVELOPE + 1);
            };

            client.refresh();

            assertEquals(trick, "no_answer", client.device("desk").code());
            assertTrue(client.added.isEmpty());
            assertArrayEquals(before, client.list());
            assertFalse(client.account.conflict());
            mailbox.onAnswer = answer -> answer;
        }
    }

    private Signed madeUp(String trick, Client client, FakeMailbox.Host host, Signed old) {
        byte[] now = client.list();
        switch (trick) {
            case "own":
                Json list = readList(now), self = AccountFormat.deviceOf(list, client.key());
                self.put("seed", hex(AccountFormat.sealSecret("seed", AccountCrypto.random(16), raw(client.key()))));
                list.put("devices", List.of(self, AccountFormat.deviceOf(list, host.key()), Json.of("kind", "client", "name", "thief",
                        "certificate", certificateOf("attic"), "key", hex(AccountCrypto.random(32)), "seed", hex(AccountCrypto.random(64)))));
                list.put("version", 50);
                return AccountFormat.signList(list, AccountCrypto.random(32));
            case "changed":
                return new Signed(new String(now, StandardCharsets.UTF_8).replace("\"laptop\"", "\"lapdog\"").getBytes(StandardCharsets.UTF_8), old.signature());
            case "none":
                return new Signed(new byte[0], new byte[0]);
            case "format":
                return new Signed("{\"format\":2}".getBytes(StandardCharsets.UTF_8), old.signature());
            default:
                return old;
        }
    }

    @Test
    public void hostileHost_canOnlyMakeTheClientAskForTheWords() {
        for (String trick : new String[] {"own", "changed", "none", "old", "format"}) {
            boolean conflict = trick.equals("own");
            Client client = create("laptop");
            FakeMailbox.Host host = addHost(client, "desk");
            Signed old = new Signed(host.list, host.signature);
            client.runs(account -> account.changeWords(client.words));
            assertAgree(client, host);
            byte[] before = client.list();
            Signed sent = madeUp(trick, client, host, old);
            host.received.clear();
            host.instead = request -> {
                Json answer = withList(request.text("type").equals("ring") ? "ring_ok" : "older", sent);
                answer.put("list_version", 50);
                answer.put("addresses", "x");
                return answer;
            };

            client.refresh();

            assertTrue(trick, host.received.size() >= 2);
            assertEquals(trick, conflict ? List.of("desk") : List.of(), client.account.conflictWith());
            if (conflict) {
                assertEquals("conflict", client.account.unconfirmed().get(0).code());
            }
            assertTrue(client.account.questions().isEmpty());
            assertEquals(trick, conflict ? "no_match" : "nothing_to_merge", client.run(account -> account.merge(client.words, "")));
            assertArrayEquals(before, client.list());

            // It can't stop a change either
            client.runs(account -> account.remove(host.key(), client.words));
            assertEquals("laptop", namesIn(client.list()));
            assertTrue(host.received.size() < 20);
        }
    }

    @Test
    public void removedComputer_cantKeepAConflict() {
        Client client = create("laptop");
        FakeMailbox.Host desk = addHost(client, "desk");
        Json list = readList(client.list());
        list.put("version", 50);
        Signed own = AccountFormat.signList(list, AccountCrypto.random(32));
        desk.instead = request -> withList("older", own);

        client.runs(account -> account.remove(desk.key(), client.words));

        assertEquals("unknown_key", client.account.unconfirmed().get(0).code());
        assertFalse(client.account.conflict());
        assertEquals("nothing_to_merge", client.run(account -> account.merge(client.words, "")));
    }

    /** Somebody with the words and a removed device's seed. */
    @Test
    public void oldKey_cantUseUpTheVersions() {
        for (boolean tooFar : new boolean[] {false, true}) {
            long above = AccountFormat.MAX_VERSION_STEP + (tooFar ? 1 : 0);
            Client client = create("laptop");
            FakeMailbox.Host desk = addHost(client, "desk"), attic = addHost(client, "attic");
            byte[] oldKey = accountKeyOf(client);
            client.runs(account -> account.remove(attic.key(), client.words));
            long before = versionOf(readList(client.list()));
            Json list = readList(client.list());
            list.put("version", before + above);
            // Doesn't open, so nobody is asked to merge
            AccountFormat.deviceOf(list, client.key()).put("seed", hex(AccountCrypto.random(64)));
            Signed forged = AccountFormat.signList(list, oldKey);
            desk.instead = request -> withList("current", forged);

            client.runs(account -> account.remove(desk.key(), client.words));

            assertEquals(before + (tooFar ? 0 : above) + 1, versionOf(readList(client.list())));
        }
    }

    @Test
    public void followingListTooFarAhead_isIgnored() {
        Client client = create("laptop");
        FakeMailbox.Host desk = addHost(client, "desk");
        byte[] before = client.list();
        Json list = readList(before);
        list.put("version", versionOf(list) + AccountFormat.MAX_VERSION_STEP + 1);
        Signed ahead = AccountFormat.signList(list, accountKeyOf(client));
        desk.instead = request -> {
            Json answer = withList("ring_ok", ahead);
            answer.put("list_version", list.get("version"));
            return answer;
        };

        client.refresh();

        assertEquals("version_limit", client.device("desk").code());
        assertArrayEquals(before, client.list());
    }

    @Test
    public void olderListOfTheSameKey_isNeverTakenOver() {
        Client client = create("laptop");
        FakeMailbox.Host desk = addHost(client, "desk");
        Signed old = new Signed(desk.list, desk.signature);
        addHost(client, "attic");
        byte[] before = client.list();
        desk.instead = request -> {
            Json answer = withList("current", old);
            answer.put("list_version", 99);
            return answer;
        };

        client.refresh();
        client.runs(Account::showCode);

        assertArrayEquals(before, client.list());
        assertFalse(client.account.conflict());
    }

    // Two changes at once

    @Test
    public void removedComputer_canStillShowARealConflict() {
        Fork both = bothChangeTheWords();

        both.laptop.runs(account -> account.remove(both.attic.key(), both.laptop.words));

        assertEquals(List.of("attic"), both.laptop.account.conflictWith());
        assertEquals("no_match", both.laptop.run(account -> account.merge(both.laptop.words, ""))); // it asks for the other words
    }

    /** The words of one side were changed twice, so its list has the higher version and the added computer would be lost. */
    @Test
    public void addedComputer_survivesTheOtherEdits() {
        FakeMailbox.Host shed = mailbox.new Host("shed", certificateOf("tablet"));
        Fork both = new Fork(fork -> join(fork.laptop, shed), fork -> {
            fork.phone.runs(account -> account.changeWords(fork.phone.words));
            fork.phone.runs(account -> account.changeWords(fork.phone.words));
        });
        Client laptop = both.laptop;

        laptop.refresh();

        assertTrue(laptop.account.conflict());
        assertTrue(namesIn(laptop.list()).contains("shed"));
        assertEquals("merge_first", laptop.run(account -> account.changeWords(laptop.words)));
        assertEquals("no_match", laptop.run(account -> account.merge(laptop.words, "")));
        laptop.runs(account -> account.merge(laptop.words, both.phone.words));
        assertEquals(both.phone.words, laptop.words);
        assertEquals("attic desk laptop phone shed", namesIn(laptop.list()));
        assertAgree(laptop, both.attic, both.desk, shed);
        both.phone.refresh();
        assertAgree(both.phone, both.desk);
    }

    @Test
    public void twoReplacedKeys_giveAThird() {
        Fork both = bothChangeTheWords();
        Client laptop = both.laptop;
        List<String> words = List.of(laptop.words, both.phone.words), keys = List.of(keyOf(laptop.list()), keyOf(both.phone.list()));

        laptop.refresh();

        assertTrue(laptop.account.conflict());
        assertTrue(laptop.account.questions().isEmpty()); // it could be made up
        laptop.runs(account -> account.merge(words.get(0), words.get(1)));
        assertFalse(keys.contains(keyOf(laptop.list())) || words.contains(laptop.words));
        assertEquals(hex(AccountFormat.signerOf(accountKeyOf(laptop))), keyOf(laptop.list()));
        assertAgree(laptop, both.attic, both.desk);
        both.phone.refresh();
        assertAgree(both.phone, both.desk);
    }

    /** The words prove one list, and then the host sends another one. */
    @Test
    public void provenList_cantBeSwapped() {
        Fork both = bothChangeTheWords();
        Client laptop = both.laptop;
        Json list = readList(both.attic.list);
        list.put("version", versionOf(list) + 1);
        Signed forged = AccountFormat.signList(list, AccountCrypto.random(32));
        laptop.refresh();
        byte[] before = laptop.list();
        laptop.answersSheet = false;
        laptop.run(account -> account.merge(laptop.words, both.phone.words));
        assertTrue(laptop.account.busy());

        both.attic.instead = request -> {
            Json answer = withList(request.text("type").equals("ring") ? "ring_ok" : "swapped", forged);
            answer.put("list_version", list.get("version"));
            return answer;
        };
        laptop.refresh();
        assertEquals("swapped", laptop.device("attic").code());

        assertEquals("no_match", laptop.run(account -> account.confirmWords(true)));
        assertArrayEquals(before, laptop.list());
    }

    @Test
    public void removalOfTheOtherSide_isAsked() {
        for (boolean stays : new boolean[] {true, false}) {
            FakeMailbox.Host shed = mailbox.new Host("shed", certificateOf("tablet"));
            Fork both = new Fork(fork -> join(fork.laptop, shed), fork -> fork.phone.runs(account -> account.remove(fork.desk.key(), fork.phone.words)));
            Client laptop = both.laptop;
            laptop.refresh();
            byte[] before = laptop.list();
            Signed theirs = new Signed(both.attic.list, both.attic.signature);

            assertEquals("undecided", laptop.run(account -> account.merge(laptop.words, "")));
            assertArrayEquals(before, laptop.list());
            assertEquals(List.of(new Question(both.desk.key(), "desk", "host", false, "", null)), laptop.account.questions());
            laptop.account.answer(both.desk.key(), stays);
            assertEquals(stays, laptop.account.questions().get(0).stays());
            laptop.runs(account -> account.merge(laptop.words, ""));

            assertEquals(stays ? "attic desk laptop phone shed" : "attic laptop phone shed", namesIn(laptop.list()));
            assertAgree(laptop, both.attic, both.desk, shed);

            // A host that goes on with the other list has nothing new
            both.attic.instead = request -> withList("older", theirs);
            laptop.runs(account -> account.remove(both.attic.key(), laptop.words));
        }
    }

    // Recovery

    @Test
    public void recovery_takesTheNewestList() {
        Client laptop = create("laptop");
        FakeMailbox.Host desk = addHost(laptop, "desk"), attic = addHost(laptop, "attic");
        desk.setOnline(false);
        addClient(laptop, "tablet");
        assertArrayEquals(laptop.list(), attic.list);
        attic.setOnline(false);
        desk.setOnline(true); // the first to answer, and it missed the tablet
        attic.setOnline(true);
        Client phone = new Client("phone");

        assertEquals("wrong_words", phone.run(account -> account.recover(laptop.code, OTHER_WORDS)));
        assertEquals("offline", phone.run(account -> account.recover(AccountFormat.recoveryCode(AccountCrypto.random(16)), laptop.words)));
        assertEquals("bad_code", phone.run(account -> account.recover(UNUSED_CODE, laptop.words)));
        assertEquals("none", phone.account.state());
        phone.runs(account -> account.recover(laptop.code, laptop.words));

        assertEquals("attic desk laptop phone tablet", namesIn(phone.list()));
        assertAgree(phone, desk, attic);
    }

    @Test
    public void accountThatIsLeftDuringARecovery_leavesNoKeyInMemory() {
        Client laptop = create("laptop");
        addHost(laptop, "desk");
        Client phone = new Client("phone");
        List<byte[]> secrets = new ArrayList<>();
        mailbox.onAnswer = answer -> {
            secrets.addAll(phone.account.secrets);
            assertTrue(secrets.stream().anyMatch(secret -> Arrays.equals(secret, accountKeyOf(laptop))));
            phone.account.leave();
            return answer;
        };

        assertEquals("no_account", phone.run(account -> account.recover(laptop.code, laptop.words)));

        assertTrue(phone.account.secrets.isEmpty());
        for (byte[] secret : secrets) {
            assertArrayEquals(new byte[secret.length], secret);
        }
    }

    // The log

    @Test
    public void log_hasNoSecrets() {
        StringBuilder log = new StringBuilder();
        Handler handler = new Handler() {
            @Override
            public void publish(LogRecord record) {
                log.append(record.getMessage()).append('\n');
            }

            @Override
            public void flush() {}

            @Override
            public void close() {}
        };
        Logger logger = Logger.getLogger(LimeLog.class.getName());
        logger.addHandler(handler);
        try {
            Client client = create("laptop");
            FakeMailbox.Host host = addHost(client, "desk");
            client.run(account -> account.changeWords("one two"));
            Json saved = client.saved();
            client.store.fails = true;
            client.run(account -> account.remove(host.key(), client.words));
            client.store.bytes = Json.of("device", saved.text("device"), "seed", saved.text("seed")).write();
            client.again();

            String text = log.toString().toLowerCase(Locale.ROOT);
            assertTrue(text.contains("the saved account is not usable: malformed") && text.contains("unable to save the account"));
            for (String secret : new String[] {client.words, client.code, client.code.substring(0, 4), host.topic(), host.key(), saved.text("device"),
                    saved.text("seed")}) {
                assertFalse(secret.isEmpty() || text.contains(secret.toLowerCase(Locale.ROOT)));
            }
        } finally {
            logger.removeHandler(handler);
        }
    }
}
