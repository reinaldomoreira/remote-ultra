package com.limelight.remote_ultra;

import static com.limelight.remote_ultra.AccountFormat.deviceOf;
import static com.limelight.remote_ultra.AccountFormat.devicesOf;
import static com.limelight.remote_ultra.AccountFormat.hex;
import static com.limelight.remote_ultra.AccountFormat.hostsOf;
import static com.limelight.remote_ultra.AccountFormat.leadsTo;
import static com.limelight.remote_ultra.AccountFormat.raw;
import static com.limelight.remote_ultra.AccountFormat.readList;
import static com.limelight.remote_ultra.AccountFormat.versionOf;

import com.limelight.LimeLog;
import com.limelight.remote_ultra.AccountFormat.Address;
import com.limelight.remote_ultra.AccountFormat.JoinKeys;
import com.limelight.remote_ultra.AccountFormat.JoinShown;
import com.limelight.remote_ultra.AccountFormat.JoinStep;
import com.limelight.remote_ultra.AccountFormat.JoinTyped;
import com.limelight.remote_ultra.AccountFormat.MergeAsks;
import com.limelight.remote_ultra.AccountFormat.Merged;
import com.limelight.remote_ultra.AccountFormat.Refusal;
import com.limelight.remote_ultra.AccountFormat.Signed;

import java.io.Closeable;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Set;
import java.util.TreeMap;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;
import java.util.function.Function;
import java.util.function.LongSupplier;
import java.util.function.Predicate;
import java.util.function.Supplier;

/**
 * The optional account of docs/account-format.md, as a client has it: the list of devices and its changes, joining from both
 * sides, and recovery. As in the desktop client (moonlight-qt/app/remote_ultra/account.cpp).
 * <p>
 * Call it only on the thread of its Loop, the main one. The methods return at once. finished() tells how one ended, with an
 * empty code if it worked; busy() is true until then and only one runs at a time. Codes are for the screens, which have the
 * texts. Nothing here is logged but codes.
 */
final class Account {
    private static final int REFRESH_SECONDS = 60;
    private static final long FIRST_TUNNEL_DELAY = 5, MAX_TUNNEL_DELAY = 300, UNANSWERED_TUNNEL_DELAY = 10; // seconds
    private static final int JOIN_INTERVAL_MS = 2000;
    private static final int LIMITED_INTERVAL_MS = 10000;
    private static final int JOINING_SECONDS = 5; // between two rings to a host that just joined
    private static final int JOIN_MISSES = 3; // the other side may be connecting again

    /** One thread on which everything of the account runs, and one other for scrypt, which takes 128 MiB each time. */
    interface Loop {
        void post(Runnable task, long delayMs);

        void inBackground(Runnable work);
    }

    /** Section 7. It is not trusted: every envelope is checked here. Both use the Loop. */
    interface Mailbox {
        int UNSENT = -1, UNANSWERED = -2;

        /** Always answers later, with the status of the mailbox and the envelope if it is 200, or with 0. UNSENT: it surely got nothing. UNANSWERED: it may have. */
        void post(String topic, byte[] envelope, Reply reply);

        /** Answers what comes to the address of a secret until it is closed. answer: null to give none. */
        Closeable listen(byte[] secret, Function<byte[], byte[]> answer, Runnable listening);

        interface Reply {
            void take(int status, byte[] envelope);

            /** Before take(), if the mailbox says how long to wait. */
            default void retryAfter(int seconds) {}
        }
    }

    interface Hosts {
        /**
         * Adds or updates a computer. Always answers later, on the Loop: false if another certificate is pinned for it, which
         * stays, and null if that is not known now.
         */
        void add(byte[] certificate, String name, List<Address> addresses, Consumer<Boolean> pinned);

        /** Whether a computer is offline while somebody looks at the app. */
        default boolean isMissed(byte[] certificate) {
            return false;
        }

        /** Makes this side of a tunnel to a computer. False if it is not offline, nobody looks at the app or there are no tunnels. */
        default boolean tunnel(byte[] certificate, TunnelListener listener) {
            return false;
        }

        /** Ends all of them, whatever they are at. */
        default void closeTunnels() {}
    }

    /** Later and on the Loop. */
    interface TunnelListener {
        /** The computer can be asked now. */
        void ready(Offer offer);

        void opened();

        /** Always, and last. */
        void ended();
    }

    /** This side of a tunnel, section 11, until the other one answers. It ends by itself if neither method is called. */
    interface Offer {
        List<Address> candidates();

        int[] ports();

        /** Erases the keys. */
        void start(byte[] send, byte[] receive, List<Address> peer);

        void cancel();
    }

    /** One value, so that a crash can't leave half of a change. */
    interface Store {
        /** Null if there is none. */
        byte[] read() throws IOException;

        void write(byte[] bytes) throws IOException;

        void erase() throws IOException;
    }

    /**
     * mailbox: null while this product has none; then nothing here does anything. certificate: DER, the one that hosts know this
     * client by. portuguese: whether to draw words of that language. internet: whether the user allows contact with it.
     * now: UTC seconds. steady: seconds of a clock that nobody sets, and that goes on while the phone sleeps.
     */
    record Config(Mailbox mailbox, Supplier<byte[]> certificate, String name, BooleanSupplier portuguese, BooleanSupplier internet, Hosts hosts,
                  Store store, LongSupplier now, LongSupplier steady, Loop loop) {}

    interface Listener {
        /** Anything that the methods below tell. */
        void changed();

        void finished(String code);

        /** Another device removed this one: the account is gone from here. notices() has it until the person has read it. */
        void removed();
    }

    /**
     * confirmed: it has our list. code: its last answer, or why there is none. otherCertificate: this computer was paired with
     * another one, which stays until the person deletes it from the list of computers.
     */
    record Device(String key, String kind, String name, boolean self, boolean confirmed, String code, boolean otherCertificate) {}

    /** A computer that doesn't have the newest list yet. */
    record Unconfirmed(String key, String name, boolean removed, String code) {}

    /**
     * What merge() needs to know. added: only the other list has it; otherwise the other list removed it. replaces: the name of the
     * device that goes if this one stays. stays: null without an answer.
     */
    record Question(String key, String name, String kind, boolean added, String replaces, Boolean stays) {}

    /**
     * "added": another device added this one. "used_code": after this one was added, another device used the same code.
     * "removed": another device removed this phone, whose account is gone from here. It has no name.
     */
    record Notice(String what, String name, String kind) {}

    /** For paper. words: empty if those that the person typed are still right. */
    record Sheet(String words, String recoveryCode) {}

    /**
     * After showCode(): "connecting", "code" (with code), "opening", "compare" (digits, name, kind, replaces), "approved" (name,
     * kind, adding). adding: this computer has not answered as one of the account yet. unreached: no computer answered, so the
     * list may be old. After enterCode(): "looking", "compare" (digits), "waiting", "joined". Both: "failed" (reason).
     */
    static final class Join {
        String state = "", code = "", digits = "", name = "", kind = "", replaces = "", reason = "";
        boolean adding, unreached;

        private Join() {}

        private Join(String state) {
            this.state = state;
        }
    }

    private enum KeyChange { NONE, NEW_SEED, NEW_WORDS }

    private static final class State {
        byte[] device; // the X25519 key of this device
        byte[] seed; // null if the list has none that opens
        byte[] list; // exactly as signed; null without an account
        byte[] signature;
        Map<String, Long> confirmed = new TreeMap<>(); // the version that each host has
        List<Json> leaving = new ArrayList<>(); // removed hosts that don't know it yet, with `dismissed` if the person doesn't want to hear of one
        boolean sheetUnsaved; // the person has not confirmed the sheet of this seed
        List<String> merged = new ArrayList<>(); // SHA-256 of lists that are part of ours: who still has one is only behind
        List<Json> notices = new ArrayList<>();

        State copy() {
            State copy = new State();
            copy.device = device;
            copy.seed = seed;
            copy.list = list;
            copy.signature = signature;
            copy.confirmed.putAll(confirmed);
            copy.leaving.addAll(leaving);
            copy.sheetUnsaved = sheetUnsaved;
            copy.merged.addAll(merged);
            copy.notices.addAll(notices);
            return copy;
        }
    }

    private static final class Showing {
        final JoinShown session;
        final JoinKeys keys;
        final boolean unreached;
        Closeable listener;
        Long since;
        Json device = new Json();
        byte[] joined;

        Showing(String code, boolean unreached) {
            this.session = new JoinShown(code);
            this.keys = AccountFormat.joinKeys(code);
            this.unreached = unreached;
        }
    }

    private static final class Typing {
        final JoinTyped session;
        final JoinKeys keys;
        final long since;
        int misses;
        boolean confirmed;
        Signed list;

        Typing(JoinTyped session, long since) {
            this.session = session;
            this.keys = AccountFormat.joinKeys(session.code);
            this.since = since;
        }
    }

    /**
     * trusted: somebody with the words of this account made it. name: of the host, which may be in no list of ours any more.
     * related: its key follows from one that ours had too, which no host can make up.
     */
    private record Other(Signed list, boolean trusted, String name, boolean related) {}

    /** What scrypt gives for an edit or a merge. */
    private static final class Keys {
        String error = "";
        byte[] words, theirWords, nextWords, nextSeed;
        byte[] mine, theirs, next;
        String host = ""; // of the first list that the words fit, which theirs signed
        byte[] theirList; // that list: the host may have sent another one since
        byte[] before; // the list that all this is for

        void erase() {
            AccountCrypto.erase(mine);
            AccountCrypto.erase(theirs);
            AccountCrypto.erase(next);
        }
    }

    private final Config config;
    private final String ownName;
    private Listener listener;
    private State state = new State();
    private int generation; // answers for an account that is gone are dropped
    private boolean busy;
    private boolean damaged;
    private String outcome;
    private Sheet sheet;
    private Runnable pending; // the change that waits for confirmWords()
    final List<byte[]> secrets = new ArrayList<>(); // the words and the account key of what runs now, until finish()

    private final Map<String, String> codes = new HashMap<>(); // the last answer of each host
    private final Map<String, Long> sent = new HashMap<>(); // the version sent to each host since the last refresh
    private final Map<String, Long> rung = new HashMap<>();
    private final Set<String> notReached = new HashSet<>(); // hosts that answered the last ring, but at none of their addresses
    private final Map<String, Long> ringDue = new HashMap<>(); // when to repeat a ring that failed. Stays while nobody looks
    private final Map<String, Long> ringDelays = new HashMap<>(); // like tunnelDelays
    private final Map<String, Integer> ringsUnanswered = new HashMap<>(); // since the mailbox last answered one
    private final Set<String> ringsLater = new HashSet<>();
    private final Map<String, TunnelAttempt> attempts = new HashMap<>(); // the newest tunnel to each, until it ends
    private final Map<String, Long> tunnelled = new HashMap<>(); // the last ring for a tunnel that may have reached each, if none opened since
    private final Map<String, Long> tunnelDelays = new HashMap<>(); // seconds until the next attempt, if this one doesn't reach the host either
    private final Set<String> unanswered = new HashSet<>(); // whose extra attempt is spent, until the mailbox answers one
    private final Set<String> tunnelsLater = new HashSet<>();
    private final Map<String, byte[]> tunnelKeys = new HashMap<>(); // private, until the host answers
    private final Set<String> located = new HashSet<>();
    private final Set<String> otherCertificate = new HashSet<>();
    private final Set<String> upToDate = new HashSet<>(); // hosts that answered with our list since the last refresh
    private String doubtedBy = ""; // the key of the host that makes it "maybe_removed"
    private final Map<String, Long> joining = new HashMap<>(); // hosts that were just told they joined, until they answer a ring
    private boolean unreached; // there are hosts, and none answered the last gather()
    private long floor; // the highest version of a list that is ours, from any host
    private Long refreshedAt;

    private final Map<String, Other> others = new TreeMap<>(); // by host
    private final Map<String, Boolean> answers = new HashMap<>();
    private byte[] answered; // the list that the answers are about

    private Join join = new Join();
    private Showing showing;
    private Typing typing;
    private boolean ticking;

    Account(Config config) {
        this.config = config;
        this.ownName = AccountFormat.fitName(config.name);
        if (available()) {
            load();
        }
    }

    // What the screens show

    /** One at a time, null for none. */
    void listen(Listener listener) {
        this.listener = listener;
    }

    /** False while this product has no mailbox: then nothing here does anything. */
    boolean available() {
        return config.mailbox != null;
    }

    boolean busy() {
        return busy;
    }

    /** How the last method ended, for a screen that was not there: null while one runs or before the first. */
    String outcome() {
        return busy ? null : outcome;
    }

    /**
     * "none", "member", "rejoin": this device has to join again before it can change anything, "maybe_removed": a computer that
     * knew this device doesn't any more, and nothing can be changed until one has our list or a newer one with this device, or
     * "damaged": what is saved can't be read, and leave() gives it up.
     */
    String state() {
        return damaged ? "damaged" : state.list == null ? "none" : state.seed == null ? "rejoin" : !doubtedBy.isEmpty() ? "maybe_removed" : "member";
    }

    List<Device> devices() {
        List<Device> devices = new ArrayList<>();
        if (state.list == null) {
            return devices;
        }
        Json mine = list();
        String self = ownKey();
        for (Json device : devicesOf(mine)) {
            String key = device.text("key");
            devices.add(new Device(key, device.text("kind"), device.text("name"), key.equals(self),
                    !device.text("kind").equals("host") || isConfirmed(key, versionOf(mine)), codeOf(key), otherCertificate.contains(key)));
        }
        return devices;
    }

    /** Without those of dismiss(). */
    List<Unconfirmed> unconfirmed() {
        List<Unconfirmed> hosts = new ArrayList<>();
        if (state.list == null) {
            return hosts;
        }
        Json mine = list();
        for (Json host : hostsOf(mine)) {
            if (!isConfirmed(host.text("key"), versionOf(mine))) {
                hosts.add(unconfirmed(host, false));
            }
        }
        for (Json host : state.leaving) {
            if (!host.flag("dismissed")) {
                hosts.add(unconfirmed(host, true));
            }
        }
        return hosts;
    }

    /** Whether one that unconfirmed() leaves out doesn't have the newest list yet either, as far as this device knows. */
    boolean hiddenUnconfirmed() {
        return state.leaving.stream().anyMatch(host -> host.flag("dismissed") && !codeOf(host.text("key")).equals("unknown_sender"));
    }

    private Unconfirmed unconfirmed(Json host, boolean removed) {
        String key = host.text("key");
        // Whatever it said
        return new Unconfirmed(key, host.text("name"), removed, conflicts(key) ? "conflict" : others.containsKey(key) ? "unknown_key" : codeOf(key));
    }

    private boolean isConfirmed(String host, long version) {
        return Objects.equals(state.confirmed.get(host), version) && !others.containsKey(host);
    }

    private String codeOf(String host) {
        String code = codes.get(host);
        return code == null ? "" : code;
    }

    /** With "maybe_removed": the name of that computer. */
    String doubtedBy() {
        return doubtedBy.isEmpty() ? "" : deviceOf(list(), doubtedBy).text("name");
    }

    /** Not to be changed. Its state is empty without a join. */
    Join join() {
        return join;
    }

    /**
     * A computer has a list that doesn't follow from ours: merge() makes one of both. Until merge() has checked it with the words,
     * it may also be one that the computer made up, and has no questions.
     */
    boolean conflict() {
        return !conflictWith().isEmpty();
    }

    /** The names of the computers with such a list. Not a removed one with a list that it may have made up: nothing would end that. */
    List<String> conflictWith() {
        List<String> names = new ArrayList<>();
        for (Map.Entry<String, Other> other : others.entrySet()) {
            if (conflicts(other.getKey())) {
                names.add(other.getValue().name);
            }
        }
        return names;
    }

    private boolean conflicts(String host) {
        Other other = others.get(host);
        return other != null && (other.trusted || other.related || !deviceOf(list(), host).isEmpty());
    }

    List<Question> questions() {
        List<Question> questions = new ArrayList<>();
        Other other = others.get(trustedOther());
        if (other == null) {
            return questions;
        }
        Json mine = list();
        Json theirs = readList(other.list.list());
        MergeAsks asks = AccountFormat.mergeAsks(mine, theirs);
        boolean asked = Arrays.equals(answered, other.list.list());
        Set<String> replaced = new HashSet<>();
        for (String key : asks.added()) {
            Json device = deviceOf(theirs, key), old = sameComputer(mine, device);
            replaced.add(old.text("key"));
            questions.add(new Question(key, device.text("name"), device.text("kind"), true, old.text("name"), asked ? answers.get(key) : null));
        }
        for (String key : asks.removed()) {
            if (!replaced.contains(key)) { // one question with the new key of the same computer
                Json device = deviceOf(mine, key);
                questions.add(new Question(key, device.text("name"), device.text("kind"), false, "", asked ? answers.get(key) : null));
            }
        }
        return questions;
    }

    /**
     * The sheet that was just made, until confirmSheet(), or confirmWords() if those are new. Only in memory: nothing keeps the
     * words. Null otherwise.
     */
    Sheet sheet() {
        return sheet;
    }

    /** The recovery code of the last sheet, until confirmSheet(). Also after a restart, but never the words. Empty otherwise. */
    String unsavedCode() {
        return state.sheetUnsaved && state.seed != null ? AccountFormat.recoveryCode(state.seed) : "";
    }

    /** What the person has to know, also after a restart, until noticed(). */
    List<Notice> notices() {
        List<Notice> notices = new ArrayList<>();
        for (Json notice : state.notices) {
            notices.add(new Notice(notice.text("what"), notice.text("name"), notice.text("kind")));
        }
        return notices;
    }

    // What the screens do

    /** Call it when the list of computers opens. Asks the computers where they are, once a minute at most. */
    void refresh() {
        if (!available() || state.list == null) {
            return;
        }
        if (refreshedAt != null && steady() - refreshedAt < REFRESH_SECONDS) {
            // What was planned ended if the app was not on screen
            new ArrayList<>(ringDue.keySet()).forEach(this::ringLater);
            new ArrayList<>(notReached).forEach(this::tunnel);
            return;
        }
        refreshedAt = steady();
        sent.clear();
        upToDate.clear();
        for (Json host : hostsOf(list())) {
            ring(host);
        }
        for (Json host : state.leaving) {
            sendList(host);
        }
    }

    /** A computer didn't answer at any address that is known. */
    void hostUnreachable(byte[] certificate) {
        if (!available() || state.list == null) {
            return;
        }
        Json host = withCertificate(list(), AccountFormat.base64(certificate));
        Long last = rung.get(host.text("key"));
        if (host.text("kind").equals("host")) {
            if (last == null || steady() - last >= REFRESH_SECONDS) {
                ring(host);
            }
            else {
                ringLater(host.text("key")); // that one may have failed before the computer was known to be offline
                tunnel(host.text("key"));
            }
        }
    }

    /** It answered a ring, but not at any of the addresses that it gave. */
    void addressesFailed(byte[] certificate) {
        if (!available() || state.list == null) {
            return;
        }
        Json host = withCertificate(list(), AccountFormat.base64(certificate));
        if (host.text("kind").equals("host")) {
            notReached.add(host.text("key"));
            tunnel(host.text("key"));
        }
    }

    void create() {
        if (!begin(false, false)) {
            return;
        }
        byte[] words = newWords();
        State next = new State();
        next.device = AccountCrypto.random(32);
        next.seed = AccountCrypto.random(16);
        next.sheetUnsaved = true;
        inBackground(() -> keyOrNull(words, next.seed), AccountCrypto::erase, key -> {
            if (key == null) {
                finish("no_memory");
                return;
            }
            held(key);
            Json list = Json.of("version", 1, "devices", new ArrayList<>(), "removed", new ArrayList<>(), "links", new ArrayList<>(),
                    "recovery_check", AccountFormat.recoveryCheck(AccountFormat.recoveryKey(next.seed)));
            addDevice(list, selfAs(next.device), next.seed);
            String error = commit(next, list, key, null);
            if (error.isEmpty()) {
                sheet = new Sheet(text(words), AccountFormat.recoveryCode(next.seed));
            }
            finish(error);
        });
    }

    void showCode() {
        if (!begin(true, true)) {
            return;
        }
        endListening();
        setJoin(new Join("connecting"));
        if (!busy) {
            return; // whoever heard of it has left
        }
        gather(() -> {
            if (!join.state.equals("connecting")) {
                finish("cancelled");
                return;
            }
            if (!obstacle().isEmpty()) {
                setJoin(new Join());
                finish(obstacle());
                return;
            }
            Showing started = new Showing(AccountFormat.newJoinCode(), unreached);
            showing = started;
            started.listener = config.mailbox.listen(started.keys.listen(), this::answerJoin, () -> {
                if (showing == started && started.since == null) {
                    started.since = steady();
                    Join shown = new Join("code");
                    shown.code = AccountFormat.printed(started.session.code);
                    shown.unreached = started.unreached;
                    setJoin(shown);
                }
            });
            startTicking();
            finish("");
        });
    }

    void approve(String words) {
        if (!begin(true, false)) {
            return;
        }
        if (!join.state.equals("compare") || showing == null) {
            finish("join_ended");
            return;
        }
        Showing approved = showing;
        edit(words, KeyChange.NONE, true, list -> {
            // Right before it signs
            if (showing != approved || approved.session.ended(steady() - approved.since)) {
                return "join_ended";
            }
            if (!Json.parse(approved.session.waiting).text("account").equals(list.text("key"))) {
                endShowing("account_changed");
                return "join_ended";
            }
            String key = approved.device.text("key");
            if (!deviceOf(list, key).isEmpty() || AccountFormat.keysOf(list, "removed").contains(key)) {
                endShowing("used_key"); // it would not be a device of the list
                return "join_ended";
            }
            return addDevice(list, approved.device, state.seed);
        }, () -> {
            approved.session.approvedAt = steady() - approved.since;
            approved.joined = Json.of("reply_to", Json.parse(approved.session.join).text("id"), "code", "joined",
                    "list", AccountFormat.base64(state.list), "signature", hex(state.signature)).write();
            Join shown = new Join("approved");
            shown.name = approved.device.text("name");
            shown.kind = approved.device.text("kind");
            shown.adding = shown.kind.equals("host");
            setJoin(shown);
        });
    }

    void enterCode(String typed) {
        if (!begin(false, true)) {
            return;
        }
        String code;
        try {
            code = AccountFormat.normalizeCode(typed, 20);
        } catch (Refusal refusal) {
            finish(refusal.code);
            return;
        }
        byte[] nonce = AccountCrypto.random(32), device = AccountCrypto.random(32);
        byte[] text = Json.of("type", "join", "id", hex(AccountCrypto.random(16)), "commit", AccountFormat.joinCommit(nonce),
                "device", selfAs(device)).write();
        typing = new Typing(new JoinTyped(code, text, nonce, device), steady());
        sendJoin();
        setJoin(new Join("looking"));
        finish("");
    }

    /** The person sees the same digits on both devices. */
    void confirmDigits() {
        if (typing != null && join.state.equals("compare")) {
            typing.confirmed = true;
            setJoin(new Join("waiting"));
            if (typing != null) { // whoever heard of it may have cancelled
                useJoined();
            }
        }
    }

    /** Ends showCode() or enterCode(), and forgets how the last one went. */
    void cancelJoin() {
        endTyping();
        endListening();
        setJoin(new Join());
    }

    void recover(String code, String typed) {
        if (!begin(false, true)) {
            return;
        }
        State next = new State();
        byte[] words;
        try {
            next.seed = AccountFormat.readRecoveryCode(code);
            words = held(AccountFormat.normalizeWords(typed));
        } catch (Refusal refusal) {
            finish(refusal.code);
            return;
        }
        next.device = AccountCrypto.random(32);
        byte[] recovery = held(AccountFormat.recoveryKey(next.seed));
        inBackground(() -> keyOrNull(words, next.seed), AccountCrypto::erase, key -> {
            if (key == null) {
                finish("no_memory");
                return;
            }
            held(key);
            askRecovery(AccountFormat.topicOf(AccountFormat.recoveryKeys(recovery).listen()), recovery, key, next.device, first -> {
                if (!first.code().equals("recovered")) {
                    finish(first.code());
                    return;
                }
                // That host may have missed a change
                List<Json> hosts = hostsOf(readList(first.list().list()));
                int[] left = {hosts.size()};
                next.list = first.list().list();
                for (Json host : hosts) {
                    askRecovery(host.text("topic"), recovery, key, next.device, step -> {
                        if (step.code().equals("recovered") && versionOf(readList(step.list().list())) > versionOf(readList(next.list))) {
                            next.list = step.list().list();
                        }
                        if (--left[0] == 0) {
                            finish(joinRecovered(next, key));
                        }
                    });
                }
            });
        });
    }

    /** next: with the newest list that a host had. */
    private String joinRecovered(State next, byte[] key) {
        Json list = readList(next.list);
        String error = addDevice(list, selfAs(next.device), next.seed);
        list.put("version", versionOf(list) + 1);
        return error.isEmpty() ? commit(next, list, key, null) : error;
    }

    void remove(String key, String words) {
        if (!begin(true, false)) {
            return;
        }
        edit(words, KeyChange.NEW_SEED, false, list -> {
            if (deviceOf(list, key).isEmpty()) {
                return "unknown_device";
            }
            if (key.equals(ownKey())) {
                return "this_device";
            }
            removeDevices(list, device -> device.text("key").equals(key));
            return "";
        }, () -> {});
    }

    void changeWords(String words) {
        if (begin(true, false)) {
            edit(words, KeyChange.NEW_WORDS, false, list -> "", () -> {});
        }
    }

    /**
     * When sheet() has new words that nothing uses yet, busy() stays true until this: whether the person wrote them down. Losing
     * them would lock the account.
     */
    void confirmWords(boolean kept) {
        Runnable change = pending;
        if (change == null) {
            return;
        }
        pending = null;
        sheet = null;
        if (kept) {
            change.run();
        }
        else {
            finish("cancelled");
        }
    }

    /** The person has the last sheet. */
    void confirmSheet() {
        if (busy) {
            return; // the sheet of confirmWords(), which is not in use yet
        }
        sheet = null;
        if (state.sheetUnsaved) {
            State next = state.copy();
            next.sheetUnsaved = false;
            replace(next);
        }
        emitChanged();
    }

    /** The person has read this one of notices(). */
    void noticed(Notice notice) {
        int place = notices().indexOf(notice);
        if (place >= 0) {
            state.notices.remove(place);
            save(state); // if that fails it comes back later, but not at once
        }
        emitChanged();
    }

    /** A removed computer that is not worth a notice any more. It is still told when it answers. */
    void dismiss(String key) {
        State next = state.copy();
        for (int i = 0; i < next.leaving.size(); i++) {
            if (next.leaving.get(i).text("key").equals(key)) {
                Json host = new Json(next.leaving.get(i));
                host.put("dismissed", true);
                next.leaving.set(i, host);
            }
        }
        if (!next.leaving.equals(state.leaving) && replace(next)) {
            emitChanged();
        }
    }

    /** Forgets the account on this device only. */
    void leave() {
        if (available()) {
            erase("no_account");
            emitChanged();
        }
    }

    /** To one of questions(). */
    void answer(String key, boolean stays) {
        Other other = others.get(trustedOther());
        if (other == null) {
            return;
        }
        if (!Arrays.equals(answered, other.list.list())) {
            answered = other.list.list();
            answers.clear();
        }
        answers.put(key, stays);
        Json mine = list();
        Json old = deviceOf(mine, key).isEmpty() ? sameComputer(mine, deviceOf(readList(other.list.list()), key)) : new Json();
        if (!old.isEmpty()) {
            answers.put(old.text("key"), !stays);
        }
        emitChanged();
    }

    /**
     * Ends with "undecided" while a question has no answer. typedTheirs: the words of the other list, if they were changed on one
     * side; empty otherwise.
     */
    void merge(String typed, String typedTheirs) {
        if (!begin(true, false)) {
            return;
        }
        byte[] words, theirWords;
        try {
            words = held(AccountFormat.normalizeWords(typed));
            theirWords = typedTheirs.isEmpty() ? words : held(AccountFormat.normalizeWords(typedTheirs));
        } catch (Refusal refusal) {
            finish(refusal.code);
            return;
        }
        gather(() -> {
            if (!conflict() || !state().equals("member")) {
                finish(!state().equals("member") ? state() : "nothing_to_merge");
                return;
            }
            // One of the two may be known to somebody
            makeKeys(words, theirWords, Arrays.equals(words, theirWords) ? words : newWords(), AccountCrypto.random(16), keys -> applyMerge(keys, false));
        });
    }

    // Helpers for lists

    private static Json withCertificate(Json list, String certificate) {
        for (Json device : devicesOf(list)) {
            if (device.text("certificate").equals(certificate)) {
                return device;
            }
        }
        return new Json();
    }

    /** The entry of the same computer in another list, empty if there is none. */
    private static Json sameComputer(Json list, Json device) {
        return device.text("certificate").isEmpty() ? new Json() : withCertificate(list, device.text("certificate"));
    }

    private static void sealFor(Json device, byte[] seed) {
        byte[] key = raw(device.text("key"));
        if (device.text("kind").equals("client")) {
            device.put("seed", hex(AccountFormat.sealSecret("seed", seed, key)));
        }
        else if (device.text("kind").equals("host")) {
            device.put("recovery", hex(AccountFormat.sealSecret("host-recovery", AccountFormat.recoveryKey(seed), key)));
        }
    }

    private static void sealForAll(Json list, byte[] seed) {
        for (Json device : devicesOf(list)) {
            sealFor(device, seed);
        }
        list.put("recovery_check", AccountFormat.recoveryCheck(AccountFormat.recoveryKey(seed)));
    }

    private static void append(Json list, String field, Json entry, int max) {
        List<Json> entries = list.objects(field);
        entries.add(entry);
        list.put(field, AccountFormat.lastOf(entries, max));
    }

    /** Takes the devices out that match, and remembers them as removed. */
    private static void removeDevices(Json list, Predicate<Json> leaves) {
        List<Json> devices = new ArrayList<>();
        for (Json device : devicesOf(list)) {
            if (!leaves.test(device)) {
                devices.add(device);
            }
            else if (!device.text("certificate").isEmpty()) { // one of an unknown kind may have none
                append(list, "removed", Json.of("key", device.text("key"), "certificate", AccountFormat.fingerprint(device.text("certificate"))),
                        AccountFormat.MAX_REMOVED);
            }
        }
        list.put("devices", devices);
    }

    /** The same computer joins again with a new key: its old entry goes. */
    private static String addDevice(Json list, Json device, byte[] seed) {
        removeDevices(list, old -> old.text("certificate").equals(device.text("certificate")));
        List<Json> devices = devicesOf(list);
        if (devices.size() >= AccountFormat.MAX_DEVICES) {
            return "full";
        }
        Json added = new Json(device);
        sealFor(added, seed);
        devices.add(added);
        list.put("devices", devices);
        return "";
    }

    /** The computers that a new list no longer has are told, as long as it takes. dismissed: without a notice. */
    private static void trackLeaving(List<Json> leaving, byte[] before, Json after, boolean dismissed) {
        for (Json host : before == null ? new ArrayList<Json>() : hostsOf(readList(before))) {
            String key = host.text("key");
            boolean known = false;
            for (Json entry : leaving) {
                known = known || entry.text("key").equals(key);
            }
            if (deviceOf(after, key).isEmpty() && !known) {
                if (dismissed) {
                    host.put("dismissed", true);
                }
                leaving.add(host);
            }
        }
        for (int i = leaving.size() - 1; i >= 0; i--) { // some are back with a new key
            if (!withCertificate(after, leaving.get(i).text("certificate")).isEmpty() || leaving.size() - i > AccountFormat.MAX_DEVICES) {
                leaving.remove(i);
            }
        }
    }

    private static String text(byte[] words) {
        StringBuilder text = new StringBuilder();
        for (byte letter : words) {
            text.append((char) letter);
        }
        return text.toString();
    }

    private static byte[] keyOrNull(byte[] words, byte[] seed) {
        try {
            return AccountFormat.accountKey(words, seed);
        } catch (Refusal refusal) {
            return null;
        }
    }

    // State

    private long steady() {
        return config.steady.getAsLong();
    }

    private byte[] newWords() {
        return held(AccountFormat.drawWords(config.portuguese.getAsBoolean()));
    }

    /** Until what runs now ends, however it does. */
    private byte[] held(byte[] secret) {
        secrets.add(secret);
        return secret;
    }

    private Json list() {
        return readList(state.list);
    }

    private String key() {
        return list().text("key");
    }

    private String ownKey() {
        return hex(AccountFormat.publicOf(state.device));
    }

    /** This client as a new device. */
    private Json selfAs(byte[] device) {
        return Json.of("kind", "client", "name", ownName, "certificate", AccountFormat.base64(config.certificate.get()),
                "key", hex(AccountFormat.publicOf(device)));
    }

    private void emitChanged() {
        if (listener != null) {
            listener.changed();
        }
    }

    private boolean begin(boolean member, boolean contacts) {
        String refusal = !available() ? "unavailable" : busy ? "busy" : typing != null ? "joining"
                : contacts && !config.internet.getAsBoolean() ? "internet_off" : damaged ? "damaged"
                : member && state.list == null ? "no_account" : !member && state.list != null ? "has_account" : "";
        if (!refusal.isEmpty()) {
            if (!busy) {
                outcome = refusal;
            }
            if (listener != null) {
                listener.finished(refusal);
            }
            return false;
        }
        busy = true;
        emitChanged();
        return busy; // whoever heard of it may have left
    }

    private void finish(String code) {
        busy = false;
        outcome = code;
        for (byte[] secret : secrets) {
            AccountCrypto.erase(secret);
        }
        secrets.clear();
        if (listener != null) {
            listener.finished(code);
        }
        emitChanged();
    }

    /** Whoever calls it later checks that the account is still the same one. */
    private <T> Consumer<T> guarded(Consumer<T> then) {
        int now = generation;
        return value -> {
            if (now == generation) {
                then.accept(value);
            }
        };
    }

    private void later(Runnable then, long delayMs) {
        Consumer<Void> task = guarded(nothing -> then.run());
        config.loop.post(() -> task.accept(null), delayMs);
    }

    /** then gets the keys. If the account is another one by then, nobody does. */
    private <T> void inBackground(Supplier<T> work, Consumer<T> erase, Consumer<T> then) {
        int now = generation;
        config.loop.inBackground(() -> {
            T result = work.get();
            config.loop.post(() -> {
                if (now == generation) {
                    then.accept(result);
                }
                else {
                    erase.accept(result);
                }
            }, 0);
        });
    }

    private void load() {
        try {
            byte[] saved = config.store.read();
            if (saved == null) {
                return;
            }
            Json from = Json.parse(saved);
            AccountCrypto.erase(saved);
            if (!from.containsKey("list") && from.containsKey("notices")) {
                state.notices = from.objects("notices"); // of an account that is gone
                return;
            }
            State loaded = new State();
            loaded.device = raw(from.text("device"));
            loaded.seed = from.text("seed").isEmpty() ? null : raw(from.text("seed"));
            Signed list = AccountFormat.readSigned(from);
            if (list == null || deviceOf(readList(list.list()), hex(AccountFormat.publicOf(loaded.device))).isEmpty()) {
                throw new Refusal("malformed");
            }
            loaded.list = list.list();
            loaded.signature = list.signature();
            Json confirmed = from.object("confirmed");
            for (String host : confirmed.keySet()) {
                loaded.confirmed.put(host, confirmed.number(host, 0));
            }
            loaded.leaving = from.objects("leaving");
            for (Object hash : from.list("merged")) {
                loaded.merged.add(String.valueOf(hash));
            }
            loaded.sheetUnsaved = from.flag("sheet_unsaved");
            loaded.notices = from.objects("notices");
            state = loaded;
        } catch (Refusal refusal) {
            LimeLog.warning("The saved account is not usable: " + refusal.code);
            damaged = true; // it could be the only seed
        } catch (IOException e) {
            LimeLog.warning("Unable to read the account");
            damaged = true;
        }
    }

    private boolean save(State state) {
        Json confirmed = new Json();
        confirmed.putAll(state.confirmed);
        byte[] bytes = state.list == null ? Json.of("notices", state.notices).write() : Json.of("device", hex(state.device), "seed", state.seed == null ? "" : hex(state.seed), "list", AccountFormat.base64(state.list),
                "signature", hex(state.signature), "confirmed", confirmed, "leaving", state.leaving, "merged", state.merged,
                "sheet_unsaved", state.sheetUnsaved, "notices", state.notices).write();
        try {
            if (state.list == null && state.notices.isEmpty()) {
                config.store.erase();
            }
            else {
                config.store.write(bytes);
            }
            return true;
        } catch (IOException e) {
            LimeLog.warning("Unable to save the account");
            return false;
        } finally {
            AccountCrypto.erase(bytes);
        }
    }

    private boolean replace(State next) {
        if (!save(next)) {
            return false;
        }
        if (state.seed != next.seed) {
            AccountCrypto.erase(state.seed);
        }
        state = next;
        return true;
    }

    /** code: how what is still running ends. */
    private void erase(String code) {
        generation++;
        AccountCrypto.erase(state.device);
        AccountCrypto.erase(state.seed);
        state = new State();
        if (code.equals("removed")) {
            state.notices.add(Json.of("what", code)); // there may be no screen to tell it now
        }
        if (!save(state)) {
            try {
                config.store.erase(); // a full disk must not keep the keys
            } catch (IOException e) {
                LimeLog.warning("Unable to erase the account");
            }
        }
        damaged = false;
        pending = null;
        sheet = null;
        codes.clear();
        sent.clear();
        rung.clear();
        notReached.clear();
        ringDue.clear();
        ringDelays.clear();
        ringsUnanswered.clear();
        ringsLater.clear();
        attempts.clear();
        tunnelled.clear();
        tunnelDelays.clear();
        unanswered.clear();
        tunnelsLater.clear();
        tunnelKeys.values().forEach(AccountCrypto::erase);
        tunnelKeys.clear();
        config.hosts.closeTunnels();
        located.clear();
        otherCertificate.clear();
        upToDate.clear();
        doubtedBy = "";
        floor = 0;
        refreshedAt = null;
        others.clear();
        answers.clear();
        answered = null;
        join = new Join();
        endListening();
        endTyping();
        joining.clear();
        if (busy) {
            finish(code);
        }
    }

    /** Why the list can't be changed now. */
    private String obstacle() {
        String now = state();
        return !now.equals("member") ? now : trustedOther().isEmpty() ? "" : "merge_first";
    }

    // The hosts

    private static String statusCode(int status) {
        return status == 404 ? "offline" : status == 504 ? "no_answer" : status == 429 ? "limited" : "no_mailbox";
    }

    private void ask(Json host, Json request, Consumer<Json> done) {
        ask(host, request, done, null);
    }

    /** Asks a host at its own address. done always gets a code: that of the host, or why there is none. */
    private void ask(Json host, Json content, Consumer<Json> done, Long hostTime) {
        String id = hex(AccountCrypto.random(16));
        Json request = new Json(content);
        request.put("id", id);
        request.put("ts", hostTime != null ? hostTime : config.now.getAsLong());
        byte[] envelope;
        try {
            envelope = AccountFormat.sealDevice(state.device, raw(host.text("key")), request.write());
        } catch (Refusal refusal) {
            later(() -> done.accept(Json.of("code", "no_answer")), 0); // a key of low order
            return;
        }
        post(host.text("topic"), envelope, (status, body) -> {
            Json answer = Json.of("code", statusCode(status), "status", status);
            if (status == 200) {
                try {
                    answer = AccountFormat.readAnswer(state.device, host.text("key"), id, body);
                } catch (Refusal refusal) {
                    answer.put("code", "no_answer"); // somebody else's, or the mailbox made it up
                }
            }
            long now = answer.number("now", -1);
            if (answer.text("code").equals("clock") && now >= 0 && hostTime == null) {
                ask(host, content, done, now);
            }
            else {
                done.accept(answer);
            }
        });
    }

    private void post(String topic, byte[] envelope, Mailbox.Reply reply) {
        int now = generation;
        config.mailbox.post(topic, envelope, (status, body) -> {
            if (now == generation) {
                reply.take(status, body);
            }
        });
    }

    private void ring(Json host) {
        String key = host.text("key");
        rung.put(key, steady());
        notReached.remove(key);
        ringDue.remove(key);
        ask(host, Json.of("type", "ring", "list_version", versionOf(list())), answer -> {
            heard(key, answer.text("code"));
            Json mine = list();
            if (!deviceOf(mine, key).text("kind").equals("host")) {
                return; // it left meanwhile
            }
            planRing(key, statusOf(answer));
            if (answer.text("code").equals("unknown_sender")) {
                notKnownBy(key);
                sendList(host); // it may not know this device yet
            }
            else if (answer.text("code").equals("ring_ok")) {
                located.add(key);
                joining.remove(key);
                if (join.state.equals("approved") && showing != null && showing.device.text("key").equals(key)) {
                    join.adding = false;
                }
                List<Address> addresses = AccountFormat.usableAddresses(answer.list("addresses"));
                locate(host, addresses);
                if (addresses.isEmpty()) {
                    notReached.add(key);
                    tunnel(key);
                }

                long version = answer.number("list_version", 0), ours = versionOf(mine);
                boolean confirmed = Objects.equals(state.confirmed.get(key), ours);
                if (version != ours && confirmed) {
                    unconfirm(key);
                    sent.remove(key); // it may have confirmed after it gave this answer, and does so again
                }
                if (version > ours) {
                    ask(host, Json.of("type", "list"), newer -> takeAnswer(host, newer));
                }
                else if (version < ours || !confirmed) {
                    sendList(host);
                }
                else {
                    confirm(key, ours, false);
                }
            }
            emitChanged();
        });
    }

    /** After a ring: whether and when to repeat it, with the delays of the tunnels. */
    private void planRing(String key, long status) {
        if (status == Mailbox.UNANSWERED) { // it may have reached the host: soon once, once after the minute, and no more
            int before = ringsUnanswered.merge(key, 1, Integer::sum) - 1;
            if (before > 1) {
                return;
            }
            ringDue.put(key, steady() + (before == 0 ? UNANSWERED_TUNNEL_DELAY : REFRESH_SECONDS));
        }
        else {
            if (status != Mailbox.UNSENT) {
                ringsUnanswered.remove(key);
            }
            if (isReached(status)) {
                ringDelays.remove(key);
                ringDue.remove(key);
                return;
            }
            long delay = ringDelays.getOrDefault(key, FIRST_TUNNEL_DELAY);
            ringDelays.put(key, Math.min(delay * 2, MAX_TUNNEL_DELAY));
            ringDue.put(key, steady() + delay);
        }
        ringLater(key);
    }

    private void ringLater(String key) {
        Long due = ringDue.get(key);
        if (due == null || !ringsLater.add(key)) {
            return;
        }
        later(() -> {
            ringsLater.remove(key);
            Long now = ringDue.get(key);
            if (now == null) {
                return; // another ring took its place
            }
            if (now > steady()) {
                ringLater(key);
                return;
            }
            Json host = deviceOf(list(), key);
            String certificate = host.text("certificate");
            if (host.text("kind").equals("host") && config.internet.getAsBoolean() && AccountFormat.isCertificate(certificate) &&
                    config.hosts.isMissed(AccountFormat.readBase64(certificate, AccountFormat.MAX_CERTIFICATE))) {
                ring(host);
            }
        }, Math.max(due - steady(), 0) * 1000);
    }

    /** What the mailbox said to a question: 200 if the host answered. */
    private static long statusOf(Json answer) {
        return answer.containsKey("reply_to") ? 200 : answer.number("status", 200);
    }

    /** Whether the question may have reached the host. */
    private static boolean isReached(long status) {
        return status != Mailbox.UNSENT && status != 404 && status != 429;
    }

    /** Only if no address leads to the host. One ring a minute that reaches it, unless a tunnel opened since. */
    private void tunnel(String key) {
        tunnel(key, false);
    }

    /** again: this follows an attempt that failed. */
    private void tunnel(String key, boolean again) {
        Json host = deviceOf(list(), key);
        String certificate = host.text("certificate");
        TunnelAttempt running = attempts.get(key);
        if (!notReached.contains(key) || tunnelsLater.contains(key) || (running != null && !running.opened) || !config.internet.getAsBoolean() ||
                !AccountFormat.isCertificate(certificate)) {
            return;
        }
        Long last = tunnelled.get(key);
        long wait = last == null ? 0 : last + REFRESH_SECONDS - steady();
        if (wait > 0) {
            tunnelLater(key, wait, true); // nothing else asks for it again while the computer stays offline
            return;
        }
        TunnelAttempt attempt = new TunnelAttempt(key, again);
        if (config.hosts.tunnel(AccountFormat.readBase64(certificate, AccountFormat.MAX_CERTIFICATE), attempt)) {
            attempts.put(key, attempt);
        }
    }

    private void tunnelLater(String key, long seconds, boolean again) {
        tunnelsLater.add(key);
        later(() -> {
            tunnelsLater.remove(key);
            tunnel(key, again);
        }, seconds * 1000);
    }

    private final class TunnelAttempt implements TunnelListener {
        private final String key;
        private final boolean again;
        private long rungAt;
        private boolean reached, opened, soon;

        TunnelAttempt(String key, boolean again) {
            this.key = key;
            this.again = again;
        }

        @Override
        public void ready(Offer offer) {
            Json host = attempts.get(key) == this ? deviceOf(list(), key) : new Json();
            if (host.isEmpty()) {
                offer.cancel(); // it or the account left meanwhile
                return;
            }
            rungAt = steady();
            reached = true; // until it is known that it did not
            tunnelled.put(key, rungAt);
            askForTunnel(host, offer, answer -> {
                long status = statusOf(answer);
                if (status == Mailbox.UNANSWERED) {
                    soon = unanswered.add(key); // the network may have dropped at that moment
                }
                else if (status != Mailbox.UNSENT) {
                    unanswered.remove(key);
                }
                reached = isReached(status);
                if (!reached || soon) {
                    tunnelled.remove(key);
                }
            });
        }

        @Override
        public void opened() {
            if (attempts.get(key) == this) {
                opened = true;
                tunnelled.remove(key);
                tunnelDelays.remove(key);
            }
        }

        @Override
        public void ended() {
            if (!attempts.remove(key, this)) {
                return;
            }
            if (!reached) {
                long delay = tunnelDelays.getOrDefault(key, FIRST_TUNNEL_DELAY);
                tunnelDelays.put(key, Math.min(delay * 2, MAX_TUNNEL_DELAY));
                if (!tunnelsLater.contains(key)) {
                    tunnelLater(key, delay, again);
                }
                return;
            }
            tunnelDelays.remove(key);
            if (soon) {
                tunnelLater(key, UNANSWERED_TUNNEL_DELAY, again);
                return;
            }
            // Also one that ended before a poll found the computer there: nothing would ask for the next
            if ((opened || !again) && !tunnelsLater.contains(key)) {
                tunnelLater(key, Math.max(rungAt + REFRESH_SECONDS - steady(), 0), !opened);
            }
        }
    }

    private void askForTunnel(Json host, Offer offer, Consumer<Json> answered) {
        String key = host.text("key");
        byte[] mine = AccountCrypto.random(32);
        tunnelKeys.put(key, mine);
        Json tunnel = AccountFormat.tunnelOffer(AccountFormat.publicOf(mine), offer.candidates(), offer.ports());
        ask(host, Json.of("type", "ring", "list_version", versionOf(list()), "tunnel", tunnel), answer -> {
            try {
                answered.accept(answer);
                Json theirs = answer.object("tunnel"); // none: it is too old, has them off or has too many
                List<Address> candidates = AccountFormat.tunnelCandidates(theirs);
                AccountFormat.TunnelKeys keys = AccountFormat.tunnelKeys(mine, raw(theirs.text("key")), state.device, raw(key));
                offer.start(keys.fromClient(), keys.fromHost(), candidates);
            } catch (Refusal refusal) {
                offer.cancel();
            } finally {
                AccountCrypto.erase(mine);
                tunnelKeys.remove(key, mine);
            }
        });
    }

    private void locate(Json host, List<Address> addresses) {
        String key = host.text("key"), certificate = host.text("certificate");
        if (addresses.isEmpty() || !AccountFormat.isCertificate(certificate)) {
            return;
        }
        byte[] der = AccountFormat.readBase64(certificate, AccountFormat.MAX_CERTIFICATE);
        config.hosts.add(der, host.text("name"), addresses, guarded(pinned -> {
            if (pinned != null && (pinned ? otherCertificate.remove(key) : otherCertificate.add(key))) {
                emitChanged();
            }
        }));
    }

    /** Once for each version until the next refresh, whatever the host answers. */
    private void sendList(Json host) {
        String key = host.text("key");
        long version = versionOf(list());
        if (Objects.equals(sent.get(key), version)) {
            return;
        }
        sent.put(key, version);
        boolean leaves = deviceOf(list(), key).isEmpty();
        ask(host, Json.of("type", "list", "list", AccountFormat.base64(state.list), "signature", hex(state.signature)), answer -> {
            String code = answer.text("code");
            if (!answer.containsKey("reply_to")) {
                sent.remove(key); // it never got there
            }
            else if (code.equals("accepted") || code.equals("same")) {
                confirm(key, version, leaves);
                if (leaves) {
                    // It is not asked again, so one that it made up would stay
                    answer.remove("list");
                    others.remove(key);
                }
                if (!located.contains(key) && !deviceOf(list(), key).isEmpty()) {
                    ring(host);
                }
            }
            takeAnswer(host, answer);
        });
    }

    private void sendToAll() {
        for (Json host : hostsOf(list())) {
            sendList(host);
        }
        for (Json host : state.leaving) {
            sendList(host);
        }
    }

    /** leaves: that list has removed the host. */
    private void confirm(String host, long version, boolean leaves) {
        if (!leaves && version == versionOf(list())) {
            upToDate.add(host);
            doubtedBy = "";
        }
        State next = state.copy();
        Long before = next.confirmed.get(host);
        next.confirmed.put(host, before == null ? version : Math.max(before, version));
        if (leaves) {
            for (int i = next.leaving.size() - 1; i >= 0; i--) {
                if (next.leaving.get(i).text("key").equals(host)) {
                    next.leaving.remove(i);
                }
            }
        }
        if (!next.confirmed.equals(state.confirmed) || !next.leaving.equals(state.leaving)) {
            replace(next);
        }
    }

    /**
     * A computer that had this device in its list has it no more. It doesn't say why, and a bad one could make it up, so this
     * erases nothing. Another computer that answered with our list knows better.
     */
    private void notKnownBy(String host) {
        if (state.confirmed.containsKey(host) && upToDate.isEmpty() && deviceOf(list(), host).text("kind").equals("host")) {
            doubtedBy = host;
        }
    }

    private void heard(String host, String code) {
        codes.put(host, code);
        if (code.equals("newer_format") || code.equals("version_limit") || code.equals("unknown_sender")) {
            unconfirm(host);
        }
    }

    /** What it confirmed before is not so any more. It stays known as one that had this device, see notKnownBy(). */
    private void unconfirm(String host) {
        Long version = state.confirmed.get(host);
        if (version != null && version != 0) {
            state.confirmed.put(host, 0L);
            save(state);
        }
    }

    private void takeAnswer(Json host, Json answer) {
        String key = host.text("key");
        heard(key, answer.text("code"));
        if (answer.text("code").equals("unknown_sender")) {
            notKnownBy(key);
        }
        Signed theirs = AccountFormat.readSigned(answer);
        if (theirs != null) {
            consider(host, theirs);
        }
        emitChanged();
    }

    /** The list that a host has. Any host can send one that it made up, or an old one. */
    private void consider(Json host, Signed theirs) {
        String from = host.text("key");
        Json mine = list(), read;
        Other known = others.remove(from);
        String code;
        try {
            code = AccountFormat.judgeList(key(), state.list, theirs);
            read = readList(theirs.list());
        } catch (Refusal refusal) {
            heard(from, refusal.code);
            return;
        }
        if (code.equals("same")) {
            confirm(from, versionOf(mine), false);
            return;
        }
        if (code.equals("bad_signature")) {
            heard(from, code);
            return;
        }
        // No list can follow the last version
        if (versionOf(read) == AccountFormat.MAX_VERSION || versionOf(read) - versionOf(mine) > AccountFormat.MAX_VERSION_STEP) {
            heard(from, "version_limit");
            return;
        }
        if (code.equals("accepted")) {
            if (follows(mine, read)) {
                takeOver(theirs);
                if (state.list != null) {
                    confirm(from, versionOf(read), false);
                }
                return;
            }
        }
        else if (AccountFormat.mergeAsks(mine, read).nothing() || state.merged.contains(hex(AccountCrypto.sha256(theirs.list())))) {
            unconfirm(from); // if it said before that it has ours
            sendList(host);
            return;
        }

        String key = mine.text("key");
        List<Json> links = mine.objects("links");
        if (leadsTo(links, read.text("key"), key)) {
            floor = Math.max(floor, versionOf(read));
        }
        boolean related = false;
        for (Json link : links) {
            String before = link.text("from");
            related = related || (leadsTo(links, before, key) && leadsTo(read.objects("links"), before, read.text("key")));
        }
        boolean trusted = !code.equals("unknown_key") || (known != null && known.trusted && Arrays.equals(known.list.list(), theirs.list()));
        others.put(from, new Other(theirs, trusted, host.text("name"), related));
    }

    /**
     * Two edits at once can leave one with a higher version that never had a device of ours: nobody removed it, so this is a merge
     * too. An entry that no longer fits in `removed` can't be told from that.
     */
    private boolean follows(Json mine, Json theirs) {
        if (theirs.list("removed").size() == AccountFormat.MAX_REMOVED || deviceOf(theirs, ownKey()).isEmpty()) {
            return true;
        }
        Set<String> known = AccountFormat.keysOf(theirs, "devices");
        known.addAll(AccountFormat.keysOf(theirs, "removed"));
        return known.containsAll(AccountFormat.keysOf(mine, "devices"));
    }

    private void takeOver(Signed theirs) {
        Json before = list(), after = readList(theirs.list());
        Json own = deviceOf(after, ownKey());
        if (!own.text("kind").equals("client")) {
            erase("removed");
            if (listener != null) {
                listener.removed();
            }
            emitChanged();
            return;
        }

        State next = state.copy();
        next.list = theirs.list();
        next.signature = theirs.signature();
        next.seed = seedOf(own, next.device, after.text("recovery_check"));
        // The device that replaced the seed has shown the sheet of the new one
        next.sheetUnsaved = next.sheetUnsaved && Arrays.equals(next.seed, state.seed);
        // The device that removed them shows the notice: one that already knows it never answers again
        trackLeaving(next.leaving, state.list, after, true);
        List<Json> added = new ArrayList<>();
        for (Json device : devicesOf(after)) {
            Json old = deviceOf(before, device.text("key"));
            // With another certificate it is another device
            if (old.isEmpty() || !old.text("kind").equals(device.text("kind")) || !Objects.equals(old.get("certificate"), device.get("certificate"))) {
                added.add(device);
                if (next.notices.size() < AccountFormat.MAX_DEVICES) { // more would only keep the person from the page where they can act
                    next.notices.add(Json.of("what", "added", "name", AccountFormat.fitName(device.text("name")), "kind", device.text("kind")));
                }
            }
        }
        if (!replace(next)) {
            return;
        }
        upToDate.clear();
        doubtedBy = "";
        if (!next.sheetUnsaved && pending == null) {
            sheet = null;
        }

        // What the others have means something else now
        Map<String, Other> had = new TreeMap<>(others);
        others.clear();
        for (Map.Entry<String, Other> other : had.entrySet()) {
            Json host = state.list == null ? new Json() : deviceOf(list(), other.getKey());
            if (!host.isEmpty()) {
                consider(host, other.getValue().list);
            }
        }

        // Last, as whoever hears of it may leave the account
        for (Json device : added) {
            if (device.text("kind").equals("host") && state.list != null) {
                ring(device);
            }
        }
        if (showing != null && !showing.session.over && showing.session.approvedAt == null && !after.text("key").equals(before.text("key"))) {
            endShowing("account_changed");
        }
    }

    /** Null if it doesn't open, or is not the one that the list is for. */
    private static byte[] seedOf(Json own, byte[] device, String recoveryCheck) {
        try {
            byte[] seed = AccountFormat.openSecret("seed", device, raw(own.text("seed")));
            return AccountFormat.recoveryCheck(AccountFormat.recoveryKey(seed)).equals(recoveryCheck) ? seed : null;
        } catch (Refusal refusal) {
            return null;
        }
    }

    private void gather(Runnable done) {
        upToDate.clear();
        unreached = false;
        gather(done, 0);
    }

    /** The newest list, from every host that is online. */
    private void gather(Runnable done, int round) {
        List<Json> hosts = hostsOf(list());
        if (hosts.isEmpty()) {
            done.run();
            return;
        }
        int[] left = {hosts.size()};
        unreached = round == 0;
        byte[] before = state.list;
        for (Json host : hosts) {
            ask(host, Json.of("type", "list"), answer -> {
                int now = generation;
                unreached = unreached && !answer.containsKey("reply_to");
                takeAnswer(host, answer);
                if (now != generation || --left[0] > 0) {
                    return;
                }
                if (!Arrays.equals(state.list, before) && round < 2) {
                    gather(done, round + 1); // it may name other hosts
                }
                else {
                    done.run();
                }
            });
        }
    }

    // Changes

    /** By host; empty if there is none. */
    private String trustedOther() {
        for (Map.Entry<String, Other> other : others.entrySet()) {
            if (other.getValue().trusted) {
                return other.getKey();
            }
        }
        return "";
    }

    /** theirWords: those that made the lists of the others. then: has the keys only until it returns. */
    private void makeKeys(byte[] words, byte[] theirWords, byte[] nextWords, byte[] nextSeed, Consumer<Keys> then) {
        Keys keys = new Keys();
        keys.words = words;
        keys.theirWords = theirWords;
        keys.nextWords = nextWords;
        keys.nextSeed = nextSeed;
        keys.before = state.list;
        boolean sameSeed = nextSeed == state.seed;
        byte[] seed = state.seed.clone(), device = state.device.clone(); // the state may change, and erases its own
        Map<String, Other> others = new TreeMap<>(this.others);
        String key = key();
        inBackground(() -> {
            try {
                keys.mine = AccountFormat.accountKey(words, seed);
                if (!hex(AccountFormat.signerOf(keys.mine)).equals(key)) {
                    keys.error = "wrong_words";
                    return keys;
                }
                for (Map.Entry<String, Other> other : others.entrySet()) {
                    Signed list = other.getValue().list;
                    keys.theirs = AccountFormat.mergeKey(key, keys.mine, device, theirWords, list);
                    if (keys.theirs != null) {
                        keys.host = other.getKey();
                        keys.theirList = list.list();
                        break;
                    }
                }
                keys.next = sameSeed ? keys.mine : AccountFormat.accountKey(nextWords, nextSeed);
            } catch (Refusal refusal) {
                keys.error = refusal.code;
            } finally {
                AccountCrypto.erase(seed);
                AccountCrypto.erase(device);
            }
            return keys;
        }, Keys::erase, made -> {
            Other other = this.others.get(keys.host);
            if (other != null && Arrays.equals(other.list.list(), keys.theirList)) {
                this.others.put(keys.host, new Other(other.list, true, other.name, other.related));
            }
            String error = !keys.error.isEmpty() ? keys.error : !Arrays.equals(this.state.list, keys.before) ? "list_changed" : "";
            if (error.isEmpty()) {
                then.accept(keys);
            }
            else {
                finish(error);
            }
            keys.erase();
        });
    }

    /** Changes the list. The words are checked by the key they give. change: gives a code if it can't. */
    private void edit(String typed, KeyChange keyChange, boolean gathered, Function<Json, String> change, Runnable done) {
        byte[] words;
        try {
            words = held(AccountFormat.normalizeWords(typed));
        } catch (Refusal refusal) {
            finish(refusal.code);
            return;
        }

        Runnable make = () -> {
            if (!obstacle().isEmpty()) {
                finish(obstacle());
                return;
            }
            byte[] nextWords = keyChange == KeyChange.NEW_WORDS ? newWords() : words;
            byte[] nextSeed = keyChange == KeyChange.NONE ? state.seed : AccountCrypto.random(16);
            Consumer<Keys> conclude = keys -> apply(keys, keyChange, change, done);
            makeKeys(words, words, nextWords, nextSeed, keys -> {
                if (keyChange != KeyChange.NEW_WORDS || !trustedOther().isEmpty()) {
                    conclude.accept(keys); // which refuses to edit if there is something to merge
                    return;
                }
                // Makes the keys again, so that they don't wait in memory
                showNewWords(nextWords, nextSeed, () -> makeKeys(words, words, nextWords, nextSeed, conclude));
            });
        };
        if (gathered) {
            make.run();
        }
        else {
            gather(make);
        }
    }

    private void showNewWords(byte[] words, byte[] seed, Runnable change) {
        pending = change;
        sheet = new Sheet(text(words), AccountFormat.recoveryCode(seed));
        emitChanged();
    }

    private void apply(Keys keys, KeyChange keyChange, Function<Json, String> change, Runnable done) {
        Json list = list();
        State next = state.copy();
        String error;
        try {
            error = obstacle().isEmpty() ? change.apply(list) : obstacle();
            if (!error.isEmpty()) {
                finish(error);
                return;
            }
            list.put("version", Math.max(versionOf(list), floor) + 1);
            if (keyChange != KeyChange.NONE) {
                append(list, "links", AccountFormat.signLink(keys.mine, AccountFormat.signerOf(keys.next)), AccountFormat.MAX_LINKS);
                sealForAll(list, keys.nextSeed);
                next.seed = keys.nextSeed;
                next.sheetUnsaved = keyChange == KeyChange.NEW_SEED; // confirmWords() was for the whole sheet
            }
            error = commit(next, list, keys.next, null);
        } catch (Refusal refusal) {
            error = refusal.code;
        }
        if (error.isEmpty()) {
            if (keyChange != KeyChange.NONE) {
                sheet = keyChange == KeyChange.NEW_SEED ? new Sheet("", AccountFormat.recoveryCode(keys.nextSeed)) : null;
            }
            done.run();
        }
        finish(error);
    }

    /** Signs, saves and sends a list. next: what is saved with it, still with the list that this one follows, if any. */
    private String commit(State next, Json list, byte[] key, Signed alsoAfter) {
        if (versionOf(list) > AccountFormat.MAX_VERSION) {
            return "version_limit";
        }
        try {
            if (!deviceOf(list, hex(AccountFormat.publicOf(next.device))).text("kind").equals("client")) {
                return "this_device"; // it would be out
            }
            // As the others will judge it
            Signed made = AccountFormat.signList(list, key);
            for (byte[] before : new byte[][] {next.list, alsoAfter == null ? null : alsoAfter.list()}) {
                if (before != null && !AccountFormat.judgeList(readList(before).text("key"), before, made).equals("accepted")) {
                    return "refused";
                }
            }
            trackLeaving(next.leaving, next.list, list, false);
            if (alsoAfter != null) {
                trackLeaving(next.leaving, alsoAfter.list(), list, false);
            }
            next.list = made.list();
            next.signature = made.signature();
            if (state.list == null) {
                next.notices.addAll(state.notices); // that the last account is gone, if nobody has read it yet
            }
        } catch (Refusal refusal) {
            return refusal.code;
        }
        if (!replace(next)) {
            return "not_saved";
        }

        others.clear();
        sent.clear();
        upToDate.clear();
        floor = 0;
        sendToAll();
        return "";
    }

    /** shown: the person has the new words, if there are any. */
    private void applyMerge(Keys keys, boolean shown) {
        Other other = others.get(keys.host);
        if (other == null || !Arrays.equals(other.list.list(), keys.theirList)) {
            finish(keys.host.isEmpty() ? "no_match" : "list_changed"); // no_match: other words, or a list that a computer made up
            return;
        }
        // Only this one is asked about, now that it is known to be real
        others.clear();
        others.put(keys.host, other);

        State next = state.copy();
        String error;
        try {
            Json theirs = readList(other.list.list());
            Merged merged = AccountFormat.mergeLists(list(), theirs, Arrays.equals(answered, other.list.list()) ? answers : new HashMap<>());
            Json list = merged.list();
            boolean newKey = merged.signer().equals("new");
            boolean newWords = newKey && !Arrays.equals(keys.nextWords, keys.words);
            if (shown && !newWords) {
                throw new Refusal("list_changed"); // the words that the person wrote down would be wrong
            }
            if (newWords && !shown) {
                byte[] words = keys.words, theirWords = keys.theirWords, nextWords = keys.nextWords, nextSeed = keys.nextSeed;
                showNewWords(nextWords, nextSeed, () -> makeKeys(words, theirWords, nextWords, nextSeed, again -> applyMerge(again, true)));
                return;
            }

            byte[] signer = keys.mine;
            if (merged.signer().equals("theirs")) {
                signer = keys.theirs;
                next.seed = AccountFormat.openSecret("seed", next.device, raw(deviceOf(theirs, ownKey()).text("seed")));
            }
            else if (newKey) {
                signer = keys.next;
                next.seed = keys.nextSeed;
                append(list, "links", AccountFormat.signLink(keys.theirs, AccountFormat.signerOf(signer)), AccountFormat.MAX_LINKS);
                if (!Arrays.equals(keys.theirs, keys.mine)) {
                    append(list, "links", AccountFormat.signLink(keys.mine, AccountFormat.signerOf(signer)), AccountFormat.MAX_LINKS);
                }
            }
            boolean newSheet = !merged.signer().equals("mine");
            if (newSheet) {
                next.sheetUnsaved = !newWords; // with new words, confirmWords() was for the whole sheet
            }
            sealForAll(list, next.seed);
            list.put("version", Math.max(versionOf(list), floor + 1));
            next.merged.add(hex(AccountCrypto.sha256(other.list.list())));
            next.merged = AccountFormat.lastOf(next.merged, AccountFormat.MAX_LINKS);
            error = commit(next, list, signer, other.list);
            if (error.isEmpty() && newSheet) {
                boolean theirWords = merged.signer().equals("theirs") && !Arrays.equals(keys.words, keys.theirWords);
                sheet = newWords ? null : new Sheet(theirWords ? text(keys.theirWords) : "", AccountFormat.recoveryCode(next.seed));
            }
        } catch (Refusal refusal) {
            error = refusal.code;
        }
        finish(error);
    }

    // Joining

    private void setJoin(Join join) {
        this.join = join;
        emitChanged();
    }

    private void endListening() {
        if (showing != null) {
            try {
                showing.listener.close();
            } catch (IOException e) {
                // it is gone anyway
            }
            showing.keys.erase();
            showing = null;
        }
    }

    /** What comes to the address behind the code. */
    private byte[] answerJoin(byte[] envelope) {
        if (showing == null || showing.since == null || state.list == null) {
            return null;
        }
        Showing now = showing;
        JoinShown session = now.session;
        long seconds = steady() - now.since;
        boolean ended = session.ended(seconds);
        byte[] answer;
        Join shown = null; // last, as whoever hears of it may end the session
        String failed = "";
        try {
            byte[] text;
            Json message = Json.parse(AccountFormat.openShared(AccountFormat.JOIN, now.keys.request(), envelope));
            JoinStep step = session.receive(seconds, envelope);
            if (step.code().equals("waiting") && session.waiting == null) {
                Json asked = message.object("device");
                boolean host = asked.text("kind").equals("host");
                for (String field : new String[] {"kind", "name", "certificate", "key", "topic"}) {
                    if (host || !field.equals("topic")) {
                        now.device.put(field, asked.text(field));
                    }
                }
                session.waiting = Json.of("reply_to", message.get("id"), "code", "waiting", "nonce", hex(AccountCrypto.random(32)), "account", key()).write();
                shown = new Join("opening"); // the code is used
            }
            if (step.code().equals("joined")) {
                text = now.joined;
                String key = now.device.text("key");
                if (now.device.text("kind").equals("host") && !located.contains(key) && !joining.containsKey(key)) {
                    joining.put(key, steady()); // it listens only once it has this
                }
            }
            else if (step.code().equals("waiting")) {
                text = session.waiting;
                if (!step.check().isEmpty() && join.state.equals("opening")) {
                    shown = new Join("compare");
                    shown.digits = step.check();
                    shown.name = now.device.text("name");
                    shown.kind = now.device.text("kind");
                    shown.replaces = withCertificate(list(), now.device.text("certificate")).text("name");
                    shown.unreached = now.unreached;
                }
            }
            else {
                text = Json.of("reply_to", message.get("id"), "code", "refused").write();
                if (!ended) {
                    failed = session.approvedAt != null ? "check_device" : "interrupted";
                }
            }
            answer = AccountFormat.sealShared(AccountFormat.JOIN, now.keys.answer(), text);
        } catch (Refusal refusal) {
            return null; // of somebody without the code
        }
        if (!failed.isEmpty()) {
            if (failed.equals("check_device")) {
                state.notices.add(Json.of("what", "used_code", "name", now.device.text("name"), "kind", now.device.text("kind")));
                save(state);
            }
            endShowing(failed);
        }
        else if (shown != null) {
            setJoin(shown);
        }
        return answer;
    }

    /** The code is spent. Its address still answers, that it refuses. */
    private void endShowing(String reason) {
        showing.session.over = true;
        Join failed = new Join("failed");
        failed.reason = reason;
        failed.name = showing.device.text("name");
        setJoin(failed);
    }

    private void startTicking() {
        if (!ticking) {
            ticking = true;
            config.loop.post(this::tick, 1000);
        }
    }

    private void tick() {
        ticking = false;
        for (Map.Entry<String, Long> entry : new ArrayList<>(joining.entrySet())) {
            String key = entry.getKey();
            Json host = state.list == null ? new Json() : deviceOf(list(), key);
            Long last = rung.get(key);
            if (host.isEmpty() || steady() - entry.getValue() >= AccountFormat.APPROVED_SECONDS) {
                joining.remove(key);
            }
            else if (last == null || steady() - last >= JOINING_SECONDS) {
                ring(host);
            }
        }

        if (showing != null && showing.since != null) {
            long seconds = steady() - showing.since;
            if (seconds >= AccountFormat.JOIN_SECONDS + AccountFormat.APPROVED_SECONDS) {
                endListening();
            }
            else if (!showing.session.over && showing.session.ended(seconds)) {
                if (showing.session.approvedAt != null) {
                    endListening();
                    setJoin(new Join());
                }
                else {
                    endShowing("expired");
                }
            }
        }
        if (showing != null || !joining.isEmpty()) {
            startTicking();
        }
    }

    /** Repeats itself until the join ends. */
    private void sendJoin() {
        if (steady() - typing.since >= AccountFormat.JOIN_SECONDS + AccountFormat.APPROVED_SECONDS) {
            endTyping("expired");
            return;
        }
        JoinTyped session = typing.session;
        byte[] text = session.waiting == null ? session.join
                : Json.of("type", "open", "id", Json.parse(session.join).text("id"), "nonce", hex(session.nonce)).write();
        post(AccountFormat.topicOf(typing.keys.listen()), AccountFormat.sealShared(AccountFormat.JOIN, typing.keys.request(), text), (status, body) -> {
            if (status == 200) {
                receiveJoin(body);
            }
            else if (status != 429 && typing.session.waiting == null && ++typing.misses == JOIN_MISSES) {
                endTyping(status == 404 ? "nobody" : statusCode(status)); // nobody: a wrong or old code, or the other side is gone
            }
            if (typing != null && typing.list == null) {
                later(this::sendJoin, status == 429 ? LIMITED_INTERVAL_MS : JOIN_INTERVAL_MS);
            }
        });
    }

    private void receiveJoin(byte[] envelope) {
        JoinStep step;
        try {
            step = typing.session.receive(envelope);
        } catch (Refusal refusal) {
            return; // not from the other side
        }
        if (step.code().equals("waiting")) {
            if (join.state.equals("looking")) {
                Join shown = new Join("compare");
                shown.digits = step.check();
                setJoin(shown);
            }
        }
        else if (step.code().equals("accepted")) {
            typing.list = step.list(); // kept until the person has compared
            useJoined();
        }
        else {
            endTyping("interrupted");
        }
    }

    private void endTyping() {
        if (typing != null) {
            typing.keys.erase();
            AccountCrypto.erase(typing.session.nonce);
            AccountCrypto.erase(typing.session.device);
            typing = null;
            generation++;
        }
    }

    private void endTyping(String reason) {
        endTyping();
        Join failed = new Join("failed");
        failed.reason = reason;
        setJoin(failed);
    }

    private void useJoined() {
        if (!typing.confirmed || typing.list == null) {
            return;
        }
        State next = new State();
        next.device = typing.session.device.clone();
        next.list = typing.list.list();
        next.signature = typing.list.signature();
        Json list = readList(next.list);
        next.seed = seedOf(deviceOf(list, hex(AccountFormat.publicOf(next.device))), next.device, list.text("recovery_check"));
        next.notices.addAll(state.notices);
        if (!save(next)) {
            endTyping("not_saved");
            return;
        }
        endTyping();
        state = next;
        setJoin(new Join("joined"));
        refresh();
    }

    // Recovery

    private void askRecovery(String topic, byte[] recoveryKey, byte[] accountKey, byte[] device, Consumer<JoinStep> done) {
        Json request = AccountFormat.recoveryRequest(accountKey, AccountFormat.publicOf(device));
        byte[] envelope = AccountFormat.sealShared(AccountFormat.RECOVERY, AccountFormat.recoveryKeys(recoveryKey).request(), request.write());
        post(topic, envelope, (status, body) -> {
            JoinStep step = new JoinStep(statusCode(status));
            if (status == 200) {
                try {
                    step = AccountFormat.recoveryAnswer(device, hex(AccountFormat.signerOf(accountKey)), request.text("id"), body);
                } catch (Refusal refusal) {
                    step = new JoinStep("no_answer"); // somebody else listens there too
                }
            }
            done.accept(step);
        });
    }
}
