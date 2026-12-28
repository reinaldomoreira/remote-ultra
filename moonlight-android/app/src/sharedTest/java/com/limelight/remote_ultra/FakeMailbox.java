package com.limelight.remote_ultra;

import com.limelight.remote_ultra.AccountFormat.Opened;
import com.limelight.remote_ultra.AccountFormat.Refusal;
import com.limelight.remote_ultra.AccountFormat.Signed;

import java.io.Closeable;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.PriorityQueue;
import java.util.function.Function;
import java.util.function.UnaryOperator;

/** The mailbox of docs/account-format.md, section 7, inside of a test, and what a hostile one can do. */
final class FakeMailbox implements Account.Mailbox {
    /** Time that passes only when a test says so. */
    static final class Loop implements Account.Loop {
        private record Task(long at, long order, Runnable work) {}

        private final PriorityQueue<Task> tasks = new PriorityQueue<>(Comparator.comparingLong(Task::at).thenComparingLong(Task::order));
        private long order;
        long nowMs = 1_000_000;

        @Override
        public void post(Runnable task, long delayMs) {
            tasks.add(new Task(nowMs + delayMs, order++, task));
        }

        @Override
        public void inBackground(Runnable work) {
            post(work, 0);
        }

        void advance(int seconds) {
            long end = nowMs + seconds * 1000L;
            while (!tasks.isEmpty() && tasks.peek().at <= end) {
                Task task = tasks.remove();
                nowMs = Math.max(nowMs, task.at);
                task.work.run();
            }
            nowMs = end;
        }

        /** What is due now, and what follows from it. */
        void settle() {
            advance(0);
        }
    }

    final Loop loop = new Loop();
    /** Who answers, by topic. Null for no answer. */
    final Map<String, List<Function<byte[], byte[]>>> members = new HashMap<>();
    /** The envelopes that came by, and what a test makes of the answers. */
    final List<byte[]> seen = new ArrayList<>();
    int refusal; // the status of every answer, if not 0
    boolean cut; // the connection is lost after each request
    UnaryOperator<byte[]> onAnswer = answer -> answer;

    @Override
    public void post(String topic, byte[] envelope, Reply reply) {
        loop.post(() -> {
            seen.add(envelope);
            if (refusal != 0) {
                loop.post(() -> reply.take(refusal, null), 0);
                return;
            }
            if (cut) {
                loop.post(() -> reply.take(UNANSWERED, null), 0);
                return;
            }
            List<Function<byte[], byte[]>> listeners = members.getOrDefault(topic, new ArrayList<>());
            for (Function<byte[], byte[]> member : new ArrayList<>(listeners)) {
                byte[] answer = member.apply(envelope);
                answer = answer == null ? null : onAnswer.apply(answer);
                if (answer != null) {
                    byte[] body = answer;
                    loop.post(() -> reply.take(200, body), 0);
                    return;
                }
            }
            loop.post(() -> reply.take(listeners.isEmpty() ? 404 : 504, null), 0);
        }, 0);
    }

    @Override
    public Closeable listen(byte[] secret, Function<byte[], byte[]> answer, Runnable listening) {
        String topic = AccountFormat.topicOf(secret);
        loop.post(() -> {
            join(topic, answer);
            listening.run();
        }, 0);
        return () -> leave(topic, answer);
    }

    void join(String topic, Function<byte[], byte[]> member) {
        members.computeIfAbsent(topic, none -> new ArrayList<>()).add(member);
    }

    void leave(String topic, Function<byte[], byte[]> member) {
        if (members.containsKey(topic)) {
            members.get(topic).remove(member);
        }
    }

    /** A computer of an account, as far as a client sees it. */
    final class Host {
        final String name;
        final String certificate; // base64
        final byte[] device = AccountCrypto.random(32);
        private final byte[] address = AccountCrypto.random(32);
        private final Function<byte[], byte[]> member = this::answer;
        private String recovery;
        String account; // the key it trusts
        byte[] list;
        byte[] signature;
        long clockIsAhead;
        List<Object> addresses = List.of(Json.of("ip", "192.0.2.7", "port", 47989));
        Json tunnel; // what it offers to a client that asks for one; null for none
        final List<Json> tunnelsAsked = new ArrayList<>();
        final List<String> received = new ArrayList<>(); // the type of each request that it understood
        /** A bad host answers what it likes. */
        Function<Json, Json> instead;

        Host(String name, String certificate) {
            this.name = name;
            this.certificate = certificate;
        }

        String key() {
            return AccountFormat.hex(AccountFormat.publicOf(device));
        }

        String topic() {
            return AccountFormat.topicOf(address);
        }

        Json entry() {
            return Json.of("kind", "host", "name", name, "certificate", certificate, "key", key(), "topic", topic());
        }

        void take(Signed newer) {
            list = newer.list();
            signature = newer.signature();
            account = AccountFormat.readList(list).text("key");
        }

        void setOnline(boolean online) {
            leave(topic(), member);
            if (recovery != null) {
                leave(recovery, member);
                recovery = null;
            }
            if (online) {
                join(topic(), member);
                Json own = AccountFormat.deviceOf(AccountFormat.readList(list), key());
                if (!own.isEmpty()) {
                    recovery = AccountFormat.topicOf(AccountFormat.recoveryKeys(AccountFormat.recoveryOf(own, device)).listen());
                    join(recovery, member);
                }
            }
        }

        /** Section 4, and the recovery of section 6. */
        private byte[] answer(byte[] envelope) {
            try {
                if (envelope[0] == AccountFormat.RECOVERY) {
                    AccountVectors.Recovered recovered = AccountVectors.recoveryReceive(device, account, list, envelope);
                    Json answer = Json.of("reply_to", recovered.id(), "code", recovered.code());
                    if (recovered.code().equals("recovered")) {
                        attach(answer);
                    }
                    return AccountFormat.sealDevice(device, recovered.to(), answer.write());
                }
                Opened opened = AccountFormat.openDevice(device, envelope);
                Json request = Json.parse(opened.text());
                received.add(request.text("type"));
                Json answer = instead != null ? instead.apply(request) : receive(opened.sender(), request);
                answer.put("reply_to", request.text("id"));
                return AccountFormat.sealDevice(device, AccountFormat.raw(opened.sender()), answer.write());
            } catch (Refusal refusal) {
                return null;
            }
        }

        private void attach(Json answer) {
            answer.put("list", AccountFormat.base64(list));
            answer.put("signature", AccountFormat.hex(signature));
        }

        private Json receive(String sender, Json request) {
            Json mine = AccountFormat.readList(list);
            boolean member = AccountFormat.deviceOf(mine, sender).text("kind").equals("client");
            Signed brought = AccountFormat.readSigned(request);
            if (!member && brought == null) {
                return Json.of("code", "unknown_sender");
            }
            long now = loop.nowMs / 1000 + clockIsAhead;
            if (Math.abs(request.number("ts", 0) - now) > 600) {
                return Json.of("code", "clock", "now", now);
            }
            if (request.text("type").equals("ring")) {
                Json answer = Json.of("code", "ring_ok", "list_version", mine.get("version"), "network", "", "addresses", addresses);
                if (request.containsKey("tunnel")) {
                    tunnelsAsked.add(request.object("tunnel"));
                    if (tunnel != null) {
                        answer.put("tunnel", tunnel);
                    }
                }
                return answer;
            }
            Json answer = Json.of("code", "current");
            if (brought != null) {
                String code = AccountFormat.judgeList(account, list, brought);
                if (code.equals("accepted")) {
                    take(brought);
                    if (AccountFormat.deviceOf(AccountFormat.readList(list), key()).isEmpty()) {
                        setOnline(false); // it has left, and never answers again
                    }
                }
                answer.put("code", code.equals("accepted") || member ? code : "unknown_sender");
                if (code.equals("accepted") || code.equals("same") || !member) {
                    return answer;
                }
            }
            attach(answer);
            return answer;
        }
    }
}
