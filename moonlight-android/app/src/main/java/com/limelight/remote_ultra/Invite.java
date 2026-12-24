package com.limelight.remote_ultra;

import com.limelight.remote_ultra.AccountFormat.Address;
import com.limelight.remote_ultra.AccountFormat.InviteAsked;
import com.limelight.remote_ultra.AccountFormat.InviteStep;
import com.limelight.remote_ultra.AccountFormat.Refusal;

import java.util.Arrays;
import java.util.List;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;
import java.util.function.LongSupplier;
import java.util.function.Supplier;

/**
 * The friend's side of an invitation link, docs/account-format.md, section 10. Call it only on the thread of its Loop, the main
 * one. Nothing is sent before ask().
 */
final class Invite {
    private static final int INTERVAL_SECONDS = 5;
    private static final int LIMIT_SECONDS = 330;
    private static final int SILENCE_SECONDS = 20;

    interface Hosts {
        /**
         * Adds a computer. Answers once, later, on the Loop: "reached", "unreachable": it is in the list, but no address answered,
         * "other_certificate": another one is pinned for it, which stays, or "not_saved".
         */
        void add(byte[] certificate, String name, List<Address> addresses, Consumer<String> result);
    }

    /** certificate, internet, steady: as in Account.Config. */
    record Config(Account.Mailbox mailbox, Supplier<byte[]> certificate, String name, BooleanSupplier internet, Hosts hosts, LongSupplier steady,
                  Account.Loop loop) {}

    private final byte[] code;
    private final Config config;
    private Runnable changed = () -> {};
    private InviteAsked asked; // null unless a request is under way
    private long since;
    private boolean serverAnswered, serverSilent;
    private String state = "", number = "", computer = "", network = "";

    Invite(byte[] code, Config config) {
        this.code = code;
        this.config = config;
    }

    /** One at a time. */
    void listen(Runnable changed) {
        this.changed = changed;
    }

    /**
     * Empty before ask(), then "asking", "number" and "adding". It ends with a result of Hosts, "no_address": approved, but there is
     * nothing to save, "refused", "busy", "nobody": the link is over or the computer is off, "timed_out": nobody decided,
     * "no_server": it never answered, "internet_off", or "ended": an answer that can't be used.
     */
    String state() {
        return state;
    }

    boolean isUnderWay() {
        return asked != null || state.equals("adding");
    }

    /** Whether it asks for a while and the server never answered, not even that the computer is silent. */
    boolean isServerSilent() {
        return state.equals("asking") && serverSilent;
    }

    /** What the friend tells the owner of the computer. */
    String number() {
        return number;
    }

    /** The name of the computer, once it approved. */
    String computer() {
        return computer;
    }

    /** The name that the owner of the computer will see. */
    String ownName() {
        return AccountFormat.fitName(config.name);
    }

    /** What the computer says of its router: "mapped", "ipv6", "cgnat", "unmapped", "off", or empty. */
    String network() {
        List<String> fields = Arrays.asList(network.split(";"));
        if (!network.startsWith("1;")) {
            return "";
        }
        if (fields.contains("v4=mapped") || fields.contains("v4=manual")) {
            return "mapped";
        }
        if (fields.contains("v6=pinholed")) {
            return "ipv6";
        }
        for (String known : new String[] {"cgnat", "unmapped", "off"}) {
            if (fields.contains("v4=" + known)) {
                return known;
            }
        }
        return "";
    }

    void ask() {
        if (isUnderWay()) {
            return;
        }
        byte[] nonce = AccountCrypto.random(32);
        byte[] ask = Json.of("type", "ask", "id", AccountFormat.hex(AccountCrypto.random(16)), "commit", AccountFormat.inviteCommit(nonce),
                "name", ownName(), "certificate", AccountFormat.base64(config.certificate.get())).write();
        InviteAsked now = new InviteAsked(code, ask, nonce);
        asked = now;
        since = config.steady.getAsLong();
        serverAnswered = serverSilent = false;
        set("asking");
        config.loop.post(() -> {
            if (asked == now && !serverAnswered) {
                serverSilent = true;
                changed.run();
            }
        }, SILENCE_SECONDS * 1000L);
        config.loop.post(() -> {
            if (asked == now) {
                timeOut();
            }
        }, LIMIT_SECONDS * 1000L);
        send(now, ask, true);
    }

    /** The person left. An approval that already came is still saved. */
    void stop() {
        if (asked != null) {
            end("");
        }
    }

    private void send(InviteAsked sender, byte[] text, boolean first) {
        if (asked != sender) {
            return;
        }
        if (!config.internet.getAsBoolean()) {
            end("internet_off");
            return;
        }
        if (config.steady.getAsLong() - since >= LIMIT_SECONDS) { // the phone slept, and the timer with it
            timeOut();
            return;
        }
        config.mailbox.post(sender.keys.topic(), AccountFormat.sealShared(AccountFormat.INVITE, sender.keys.request(), text), new Account.Mailbox.Reply() {
            private int seconds = INTERVAL_SECONDS;

            @Override
            public void retryAfter(int least) {
                seconds = Math.max(seconds, least);
            }

            @Override
            public void take(int status, byte[] envelope) {
                if (asked != sender) {
                    return;
                }
                if (status != 0) {
                    serverAnswered = true;
                    if (serverSilent) {
                        serverSilent = false;
                        changed.run();
                    }
                }
                if (status == 404 && first) {
                    end("nobody");
                    return;
                }
                boolean opens = status == 200 && receive(envelope) && text == sender.ask;
                if (asked == sender) {
                    byte[] next = opens ? Json.of("type", "open", "id", Json.parse(sender.ask).text("id"), "nonce", AccountFormat.hex(sender.nonce)).write() : text;
                    config.loop.post(() -> send(sender, next, false), opens ? 0 : seconds * 1000L);
                }
            }
        });
    }

    /** Whether it says that the request waits. */
    private boolean receive(byte[] envelope) {
        InviteStep step;
        try {
            step = asked.receive(envelope);
        } catch (Refusal refusal) {
            return false; // not from the computer: as if nobody had answered
        }
        switch (step.code()) {
            case "waiting" -> {
                number = step.check();
                if (!state.equals("number")) {
                    set("number");
                }
                return true;
            }
            case "approved" -> approved(step.answer());
            default -> end(step.code());
        }
        return false;
    }

    private void approved(Json answer) {
        computer = answer.text("name");
        network = answer.text("network");
        List<Address> addresses = AccountFormat.usableAddresses(answer.list("addresses"));
        if (addresses.isEmpty()) {
            end("no_address");
            return;
        }
        end("adding");
        config.hosts.add(AccountFormat.readBase64(answer.get("certificate"), AccountFormat.MAX_CERTIFICATE), computer, addresses, this::set);
    }

    private void timeOut() {
        end(state.equals("number") ? "timed_out" : serverAnswered ? "nobody" : "no_server");
    }

    private void end(String how) {
        asked = null;
        set(how);
    }

    private void set(String now) {
        state = now;
        changed.run();
    }
}
