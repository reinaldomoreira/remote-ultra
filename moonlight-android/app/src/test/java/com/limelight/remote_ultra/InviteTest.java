package com.limelight.remote_ultra;

import static com.limelight.remote_ultra.AccountFormat.hex;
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
import com.limelight.remote_ultra.AccountFormat.InviteAsked;
import com.limelight.remote_ultra.AccountFormat.InviteKeys;
import com.limelight.remote_ultra.AccountFormat.InviteStep;
import com.limelight.remote_ultra.AccountFormat.Refusal;

import org.junit.Test;

import java.io.Closeable;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;
import java.util.function.Function;

import okio.ByteString;

/** The friend's side of an invitation link: its format against the shared vectors, and its steps. */
public class InviteTest {
    // The format

    @Test
    public void links_matchTheVectors() {
        each("invite", "links", row -> assertArrayEquals(ByteString.decodeBase64(row.text("code")).toByteArray(), AccountFormat.readInvite(row.text("input"))));
    }

    @Test
    public void longText_isRefusedAtOnce() {
        String code = AccountVectors.read("invite").object("keys").text("code"), room = " ".repeat(AccountFormat.MAX_INVITE_LINK - code.length());

        assertEquals(33, AccountFormat.readInvite(room + code).length);
        for (String text : new String[] {room + " " + code, " ".repeat(500_000) + "x", "https://" + "/invite/".repeat(100_000)}) {
            assertEquals("bad_code", assertThrows(Refusal.class, () -> AccountFormat.readInvite(text)).code);
        }
    }

    @Test
    public void keys_matchTheVector() {
        Json expect = AccountVectors.read("invite").object("keys");
        InviteKeys keys = AccountFormat.inviteKeys(AccountFormat.readInvite(expect.text("code")));

        assertEquals(expect.text("topic"), keys.topic());
        assertEquals(expect.text("request"), hex(keys.request()));
        assertEquals(expect.text("answer"), hex(keys.answer()));
    }

    @Test
    public void openedEnvelopes_matchTheVectors() {
        each("invite", "open", row -> assertEquals(row.text("text"),
                new String(AccountFormat.openInvite(bytes(row, "key"), envelopeOf(row)), StandardCharsets.UTF_8)));
    }

    @Test
    public void commitment_matchesTheVector() {
        Json expect = AccountVectors.read("invite").object("commit");

        assertEquals(expect.text("commit"), AccountFormat.inviteCommit(bytes(expect, "nonce")));
    }

    @Test
    public void promisedCertificate_matchesTheVector() {
        Json expect = AccountVectors.read("invite").object("certificate");

        assertEquals(expect.text("host"), AccountFormat.inviteHost(bytes(expect, "salt"), AccountFormat.readBase64(expect.text("certificate"), 2048)));
    }

    @Test
    public void numbers_matchTheVectors() {
        each("invite", "check", row -> assertEquals(row.text("check"),
                AccountFormat.inviteCheck(utf8(row, "ask"), utf8(row, "waiting"), bytes(row, "nonce"))));
    }

    @Test
    public void answers_matchTheVectors() {
        each("invite", "friend", row -> {
            InviteAsked session = new InviteAsked(AccountFormat.readInvite(row.text("code")), utf8(row, "ask"), bytes(row, "nonce"));
            for (Json step : row.objects("steps")) {
                InviteStep result = new InviteStep("");
                String error = "";
                try {
                    result = session.receive(bytes(step, "envelope"));
                } catch (Refusal refusal) {
                    error = refusal.code;
                }
                assertEquals(step.text("name"), step.text("error"), error);
                assertEquals(step.text("name"), step.text("expect"), result.code());
                assertEquals(step.text("name"), step.text("check"), result.check());
                assertEquals(step.text("name"), result.code().equals("approved"), result.answer() != null);
                if (result.answer() != null) {
                    Json host = step.object("host");
                    assertEquals(host.text("name"), result.answer().text("name"));
                    assertEquals(host.text("certificate"), result.answer().text("certificate"));
                    assertEquals(AccountFormat.usableAddresses(host.list("addresses")), AccountFormat.usableAddresses(result.answer().list("addresses")));
                }
            }
        });
    }

    @Test
    public void damagedLink_isStillMeantAsAnInvitation() {
        assertTrue(InviteActivity.isMeantAsInvite("https://example.com/invite/#AY4"));
        assertTrue(InviteActivity.isMeantAsInvite("remote-ultra:quit"));
        assertFalse(InviteActivity.isMeantAsInvite("192.168.1.5:47989"));
        assertFalse(InviteActivity.isMeantAsInvite("desk.example"));
        assertFalse(InviteActivity.isMeantAsInvite("fd00::7"));
    }

    // The steps

    private record Added(byte[] certificate, String name, List<Address> addresses, Consumer<String> result) {}

    private static final Json LISTS = AccountVectors.read("list");

    private final FakeMailbox mailbox = new FakeMailbox();
    private final InvitePeer desk = new InvitePeer(mailbox, AccountPeer.certificateOf(LISTS, "desk"));
    private final List<Added> added = new ArrayList<>();
    private final List<String> states = new ArrayList<>();
    private boolean internet = true;
    private int status; // what the mailbox says instead of passing the next request on, 0 for nothing, -1 for no connection until it changes
    private int retryAfter;
    private int sent;
    private final Account.Mailbox moody = new Account.Mailbox() {
        @Override
        public void post(String topic, byte[] envelope, Reply reply) {
            sent++;
            if (status == 0) {
                mailbox.post(topic, envelope, reply);
                return;
            }
            int now = Math.max(status, 0), wait = retryAfter;
            status = Math.min(status, 0);
            mailbox.loop.post(() -> {
                if (wait > 0) {
                    reply.retryAfter(wait);
                }
                reply.take(now, null);
            }, 0);
        }

        @Override
        public Closeable listen(byte[] secret, Function<byte[], byte[]> answer, Runnable listening) {
            throw new AssertionError("the friend doesn't listen");
        }
    };
    private final Invite invite = new Invite(desk.code, new Invite.Config(moody,
            () -> AccountFormat.readBase64(AccountPeer.certificateOf(LISTS, "phone"), 2048), "Ana's\nphone", () -> internet,
            (certificate, name, addresses, result) -> added.add(new Added(certificate, name, addresses, result)),
            () -> mailbox.loop.nowMs / 1000, mailbox.loop));

    public InviteTest() {
        invite.listen(() -> states.add(invite.state()));
    }

    private void ask() {
        invite.ask();
        mailbox.loop.settle();
    }

    private void decide(String code) {
        desk.decided = code;
        mailbox.loop.advance(5);
    }

    @Test
    public void nothingIsSent_beforeThePersonAsks() {
        mailbox.loop.advance(600);

        assertEquals("", invite.state());
        assertEquals(0, sent);
    }

    @Test
    public void withoutContactWithTheInternet_nothingIsSent() {
        internet = false;
        ask();

        assertEquals("internet_off", invite.state());
        assertEquals(0, sent);
    }

    @Test
    public void contactTurnedOff_endsTheRequest() {
        ask();
        int before = sent;
        internet = false;
        mailbox.loop.advance(5);

        assertEquals("internet_off", invite.state());
        assertEquals(before, sent);
    }

    @Test
    public void bothSides_haveTheSameNumber() {
        ask();

        assertEquals("number", invite.state());
        assertEquals(desk.number, invite.number());
        assertEquals("Ana'sphone", desk.received.get(0).text("name"));
        assertEquals(AccountPeer.certificateOf(LISTS, "phone"), desk.received.get(0).text("certificate"));
    }

    @Test
    public void nonce_isShownOnlyAfterTheComputersAnswer() {
        ask();

        assertEquals(2, desk.received.size());
        assertFalse(desk.received.get(0).containsKey("nonce"));
        assertEquals("open", desk.received.get(1).text("type"));
    }

    @Test
    public void whileTheOwnerDecides_itOpensEveryFiveSeconds() {
        ask();
        mailbox.loop.advance(4);
        assertEquals(2, sent);
        mailbox.loop.advance(6);

        assertEquals(4, sent);
        assertEquals(desk.received.get(1), desk.received.get(3));
        assertEquals(List.of("asking", "number"), states);
    }

    @Test
    public void approval_addsTheComputerWithItsCertificate() {
        ask();
        decide("approved");

        assertEquals("adding", invite.state());
        assertEquals("desk", invite.computer());
        assertEquals(1, added.size());
        assertEquals("desk", added.get(0).name);
        assertEquals(AccountPeer.certificateOf(LISTS, "desk"), AccountFormat.base64(added.get(0).certificate));
        assertEquals(List.of(new Address("192.0.2.7", 47989)), added.get(0).addresses);
        added.get(0).result.accept("reached");
        assertEquals("reached", invite.state());
        int before = sent;
        mailbox.loop.advance(600);
        assertEquals(before, sent);
        assertEquals("reached", invite.state());
    }

    @Test
    public void approvalWithoutAUsableAddress_savesNothing() {
        desk.addresses = List.of(Json.of("ip", "127.0.0.1", "port", 47989));
        ask();
        decide("approved");

        assertEquals("no_address", invite.state());
        assertEquals("cgnat", invite.network());
        assertTrue(added.isEmpty());
    }

    @Test
    public void approvalWithAnotherCertificate_savesNothing() {
        ask();
        desk.onAnswer = answer -> {
            answer.put("certificate", AccountPeer.certificateOf(LISTS, "laptop"));
            return answer;
        };
        decide("approved");

        assertEquals("ended", invite.state());
        assertTrue(added.isEmpty());
    }

    @Test
    public void approvalWithoutANumber_savesNothing() {
        desk.decided = "approved";
        ask();

        assertEquals("ended", invite.state());
        assertTrue(added.isEmpty());
    }

    @Test
    public void routerOfTheComputer_givesTheReason() {
        String[][] cases = {{"1;v4=mapped;v6=none", "mapped"}, {"1;v4=manual;v6=none", "mapped"}, {"1;v4=cgnat;v6=pinholed", "ipv6"},
                {"1;v4=unmapped;v6=unverified", "unmapped"}, {"1;v4=off;v6=none", "off"}, {"2;v4=off", ""}, {"", ""}, {";;", ""}};
        ask();
        for (String[] row : cases) {
            desk.network = row[0];
            decide("approved");
            assertEquals(row[0], row[1], invite.network());
            added.get(added.size() - 1).result.accept("unreachable");
            desk.decided = null;
            ask();
        }
    }

    @Test
    public void refusal_endsTheRequest() {
        ask();
        decide("refused");

        assertEquals("refused", invite.state());
    }

    @Test
    public void busyComputer_endsTheRequest() {
        desk.decided = "busy";
        ask();

        assertEquals("busy", invite.state());
        mailbox.loop.advance(600);
        assertEquals(1, sent);
    }

    @Test
    public void nobodyThereAtFirst_endsTheRequest() {
        desk.setOnline(false);
        ask();

        assertEquals("nobody", invite.state());
        assertEquals(1, sent);
    }

    @Test
    public void nobodyThereLater_triesAgain() {
        ask();
        desk.setOnline(false);
        mailbox.loop.advance(5);
        assertEquals("number", invite.state());
        desk.setOnline(true);
        decide("approved");

        assertEquals("adding", invite.state());
    }

    @Test
    public void failureOfTheMailbox_sendsTheSameAgain() {
        status = 504;
        ask();
        assertEquals("asking", invite.state());
        assertTrue(desk.received.isEmpty());
        mailbox.loop.advance(5);

        assertEquals("number", invite.state());
        assertEquals("ask", desk.received.get(0).text("type"));
    }

    @Test
    public void silentServer_isToldAfter20SecondsUntilItAnswers() {
        status = -1;
        ask();
        mailbox.loop.advance(19);
        assertFalse(invite.isServerSilent());
        mailbox.loop.advance(1);
        assertTrue(invite.isServerSilent());
        assertEquals(List.of("asking", "asking"), states);
        status = 504;
        mailbox.loop.advance(4);
        assertTrue(invite.isServerSilent());
        mailbox.loop.advance(1);

        assertFalse(invite.isServerSilent());
        assertEquals(List.of("asking", "asking", "asking"), states);
        mailbox.loop.advance(5);
        assertEquals("number", invite.state());
    }

    @Test
    public void silentComputer_isNotASilentServer() {
        mailbox.onAnswer = answer -> null;
        ask();
        mailbox.loop.advance(30);

        assertEquals("asking", invite.state());
        assertFalse(invite.isServerSilent());
    }

    @Test
    public void mailboxThatAsksToWait_isLeftAlone() {
        status = 429;
        retryAfter = 40;
        ask();
        mailbox.loop.advance(39);
        assertEquals(1, sent);
        mailbox.loop.advance(1);

        assertEquals("number", invite.state());
    }

    @Test
    public void answerThatDoesNotOpen_isIgnored() {
        ask();
        mailbox.onAnswer = answer -> new byte[answer.length];
        mailbox.loop.advance(10);
        assertEquals("number", invite.state());
        mailbox.onAnswer = answer -> answer;
        decide("approved");

        assertEquals("adding", invite.state());
    }

    @Test
    public void nobodyDecides_endsAfter330Seconds() {
        ask();
        mailbox.loop.advance(329);
        assertEquals("number", invite.state());
        mailbox.loop.advance(1);

        assertEquals("timed_out", invite.state());
        int before = sent;
        mailbox.loop.advance(600);
        assertEquals(before, sent);
    }

    @Test
    public void withoutAnyConnection_theServerIsNotReached() {
        status = -1;
        ask();
        mailbox.loop.advance(330);

        assertEquals("no_server", invite.state());
    }

    @Test
    public void serverWithoutTheComputersAnswer_meansNobodyIsThere() {
        ask();
        decide("refused");
        mailbox.onAnswer = answer -> null;
        ask(); // the number of the request before doesn't count
        mailbox.loop.advance(330);

        assertEquals("nobody", invite.state());
    }

    @Test
    public void askingAgain_isANewRequest() {
        ask();
        decide("refused");
        desk.decided = null;
        Json first = desk.received.get(0);
        desk.received.clear();
        ask();

        assertEquals("number", invite.state());
        assertNotEquals(first.text("id"), desk.received.get(0).text("id"));
        assertNotEquals(first.text("commit"), desk.received.get(0).text("commit"));
        assertEquals(desk.number, invite.number());
        mailbox.loop.advance(329); // the time of the first one doesn't end it
        assertEquals("number", invite.state());
    }

    @Test
    public void askingTwice_isOneRequest() {
        invite.ask();
        invite.ask();
        mailbox.loop.settle();

        assertEquals(2, sent);
    }

    @Test
    public void leaving_stopsTheRequest() {
        ask();
        invite.stop();
        decide("approved");

        assertEquals("", invite.state());
        assertEquals(2, sent);
        assertTrue(added.isEmpty());
    }

    @Test
    public void leavingAfterTheApproval_stillSavesTheComputer() {
        ask();
        decide("approved");
        invite.stop();

        assertEquals("adding", invite.state());
        assertTrue(invite.isUnderWay());
        added.get(0).result.accept("unreachable");
        assertEquals("unreachable", invite.state());
    }
}
