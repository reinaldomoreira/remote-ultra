package com.limelight.remote_ultra;

import java.util.ArrayList;
import java.util.List;
import java.util.function.Function;
import java.util.function.UnaryOperator;

/** A computer that made an invitation link, as far as one friend sees it. */
final class InvitePeer {
    private static final String NONCE = AccountFormat.hex(AccountCrypto.random(32));

    final byte[] code;
    final AccountFormat.InviteKeys keys;
    final List<Json> received = new ArrayList<>();
    /** What a test makes of an answer. */
    UnaryOperator<Json> onAnswer = answer -> answer;
    /** What the owner decided on the request: a code, null until then. */
    String decided;
    String network = "1;v4=cgnat;v6=none";
    List<Object> addresses = List.of(Json.of("ip", "192.0.2.7", "port", 47989));
    private final FakeMailbox mailbox;
    private final String certificate; // base64
    private final byte[] salt = AccountCrypto.random(32);
    private final Function<byte[], byte[]> member = this::answer;
    private byte[] ask, waiting;
    String number; // what the owner has to hear

    InvitePeer(FakeMailbox mailbox, String certificate) {
        this.mailbox = mailbox;
        this.certificate = certificate;
        code = AccountCrypto.join(new byte[] {1}, AccountCrypto.random(32));
        keys = AccountFormat.inviteKeys(code);
        setOnline(true);
    }

    void setOnline(boolean online) {
        mailbox.leave(keys.topic(), member);
        if (online) {
            mailbox.join(keys.topic(), member);
        }
    }

    private byte[] answer(byte[] envelope) {
        byte[] text = AccountFormat.openInvite(keys.request(), envelope);
        Json request = Json.parse(text), answer;
        received.add(request);
        if (request.text("type").equals("ask")) {
            ask = text;
            number = null;
        }
        else if (AccountFormat.inviteCommit(AccountFormat.raw(request.text("nonce"))).equals(Json.parse(ask).text("commit"))) {
            number = AccountFormat.inviteCheck(ask, waiting, AccountFormat.raw(request.text("nonce")));
        }
        if (decided == null) {
            answer = Json.of("code", "waiting", "nonce", NONCE,
                    "host", AccountFormat.inviteHost(salt, AccountFormat.readBase64(certificate, AccountFormat.MAX_CERTIFICATE)));
        }
        else if (decided.equals("approved")) {
            answer = Json.of("code", decided, "name", "desk", "salt", AccountFormat.hex(salt), "certificate", certificate,
                    "addresses", addresses, "network", network);
        }
        else {
            answer = Json.of("code", decided);
        }
        answer.put("reply_to", request.text("id"));
        byte[] bytes = onAnswer.apply(answer).write();
        if (decided == null) {
            waiting = bytes;
        }
        return AccountFormat.sealShared(AccountFormat.INVITE, keys.answer(), bytes);
    }
}
