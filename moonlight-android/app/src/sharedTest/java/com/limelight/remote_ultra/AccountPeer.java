package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;

import com.limelight.remote_ultra.AccountFormat.JoinKeys;
import com.limelight.remote_ultra.AccountFormat.JoinTyped;

import java.io.IOException;
import java.util.function.BooleanSupplier;

/** A device with an account of its own at a {@link FakeMailbox}, for the tests of the screens. It keeps what it saves in memory. */
final class AccountPeer implements Account.Store {
    private final FakeMailbox mailbox;
    private final String name;
    private final String certificate; // base64
    private final BooleanSupplier internet;
    private byte[] saved;
    boolean full; // nothing can be saved
    Account account;

    AccountPeer(FakeMailbox mailbox, String name, String certificate, BooleanSupplier internet) {
        this.mailbox = mailbox;
        this.name = name;
        this.certificate = certificate;
        this.internet = internet;
        restart();
    }

    /** As if Android had ended the app. */
    void restart() {
        FakeMailbox.Loop loop = mailbox.loop;
        account = new Account(new Account.Config(mailbox, () -> AccountFormat.readBase64(certificate, 2048), name, () -> false, internet,
                (certificate, name, addresses, pinned) -> loop.post(() -> pinned.accept(true), 0), this, () -> loop.nowMs / 1000, () -> loop.nowMs / 1000, loop));
    }

    /** The certificate of a device of the vectors. lists: list.json there. */
    static String certificateOf(Json lists, String name) {
        for (Json device : AccountFormat.devicesOf(AccountFormat.readList(AccountVectors.utf8(lists.object("lists"), "V6")))) {
            if (device.text("name").equals(name)) {
                return device.text("certificate");
            }
        }
        throw new IllegalArgumentException(name);
    }

    @Override
    public byte[] read() {
        return saved == null ? null : saved.clone();
    }

    @Override
    public void write(byte[] bytes) throws IOException {
        if (full) {
            throw new IOException("full");
        }
        saved = bytes.clone();
    }

    @Override
    public void erase() {
        saved = null;
    }

    /** A minute later, the person looks at the computers. */
    void refresh() {
        mailbox.loop.advance(60);
        account.refresh();
        mailbox.loop.settle();
    }

    /** What a computer does with a code. */
    static final class HostJoin {
        final String digits;
        private final FakeMailbox mailbox;
        private final FakeMailbox.Host host;
        private final JoinTyped session;
        private final JoinKeys keys;

        HostJoin(FakeMailbox mailbox, FakeMailbox.Host host, String code) {
            this.mailbox = mailbox;
            this.host = host;
            byte[] nonce = AccountCrypto.random(32);
            session = new JoinTyped(AccountFormat.normalizeCode(code, 20), Json.of("type", "join", "id", AccountFormat.hex(AccountCrypto.random(16)),
                    "commit", AccountFormat.joinCommit(nonce), "device", host.entry()).write(), nonce, host.device);
            keys = AccountFormat.joinKeys(session.code);
            send(session.join);
            digits = open().check();
        }

        /** After the approval: it has the list and answers from now on. */
        void complete() {
            AccountFormat.JoinStep step = open();
            assertEquals("accepted", step.code());
            host.take(step.list());
            host.setOnline(true);
        }

        private AccountFormat.JoinStep open() {
            return send(Json.of("type", "open", "id", Json.parse(session.join).text("id"), "nonce", AccountFormat.hex(session.nonce)).write());
        }

        private AccountFormat.JoinStep send(byte[] text) {
            AccountFormat.JoinStep[] step = new AccountFormat.JoinStep[1];
            mailbox.post(AccountFormat.topicOf(keys.listen()), AccountFormat.sealShared(AccountFormat.JOIN, keys.request(), text),
                    (status, body) -> step[0] = session.receive(body));
            mailbox.loop.settle();
            return step[0];
        }
    }
}
