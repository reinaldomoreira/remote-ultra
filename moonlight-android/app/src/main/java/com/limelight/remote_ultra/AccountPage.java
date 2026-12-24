package com.limelight.remote_ultra;

import com.limelight.R;
import com.limelight.remote_ultra.Account.Device;
import com.limelight.remote_ultra.Account.Join;
import com.limelight.remote_ultra.Account.Notice;
import com.limelight.remote_ultra.Account.Question;
import com.limelight.remote_ultra.Account.Sheet;
import com.limelight.remote_ultra.Account.Unconfirmed;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ThreadLocalRandom;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;
import java.util.function.Function;
import java.util.function.LongSupplier;
import java.util.stream.Collectors;

/**
 * What the screens of the account show, and what the person does there, without the views. As in the desktop client
 * (AccountPage.qml and AccountDialogs.qml beside moonlight-qt/app/remote_ultra/account.cpp), in the same order. It lives as long
 * as the app, not as an activity, so that turning the phone loses nothing. Nothing of it is saved: it has the words.
 * On the thread of the account.
 */
final class AccountPage implements Account.Listener {
    /** The language may change while this lives. */
    interface Texts {
        String get(int id, Object... values);
    }

    /** NAME: of a device. WORD, CODE and DIGITS: large. CODE_FIELD: for capital letters. */
    enum Kind { HEADING, NAME, TEXT, WORD, CODE, DIGITS, FIELD, CODE_FIELD, MAIN_BUTTON, BUTTON, QUESTION }

    /**
     * One thing on the screen, from top to bottom. id: the same one is still the same thing after a change. spoken: for a screen
     * reader. action: of a button, or of the Enter key in a field; null in a field if another field follows. chosen, choose: of a
     * QUESTION, whose answers are yes and no.
     */
    record Item(Kind kind, String id, String text, String spoken, boolean enabled, Runnable action, Boolean chosen, Consumer<Boolean> choose) {
        boolean isField() {
            return kind == Kind.FIELD || kind == Kind.CODE_FIELD;
        }
    }

    /** For a dialog on any screen. question: with yes and no. closed: true for yes. Not called if the dialog could not stay. */
    record Message(Function<Texts, String> text, boolean question, Consumer<Boolean> closed) {}

    /** The recovery sheet. It stays until the person says that they have it: nothing shows the words again. */
    private static final class SheetSteps {
        final String[] words; // null if the person has them
        final String code;
        final boolean again; // after a restart
        final int[] asked = new int[2]; // which of the words
        String step;
        final Map<String, String> files = new LinkedHashMap<>(); // the names of the saved ones, by address: two folders may have the same name
        boolean notSaved;
        int wrong; // tries

        SheetSteps(String words, String code, boolean again) {
            this.words = words.isEmpty() ? null : words.split(" ");
            this.code = code;
            this.again = again;
            step = this.words == null ? "code" : "words";
            asked[0] = ThreadLocalRandom.current().nextInt(4);
            asked[1] = ThreadLocalRandom.current().nextInt(asked[0] + 1, 5);
        }

        String savedAs() {
            return String.join(", ", files.values());
        }
    }

    private final Account account;
    private final BooleanSupplier internet;
    private final LongSupplier steady;
    private final Runnable changed;

    /** What is in the fields, by their id. */
    final Map<String, String> typed = new HashMap<>();
    String focused; // the field that had the keys last, for the next activity
    private final Deque<Message> messages = new ArrayDeque<>();
    private Object owner; // the activity that shows the page; null if none does
    private String step = ""; // "" for the list of devices, "add", "join", "recover", "remove", "words" or "merge"
    private Device removing;
    private boolean recovered;
    private long codeSince;
    private SheetSteps sheet;
    private Sheet seenSheet;
    private boolean newWordsInUse = true; // false from the person's yes until they are
    private String seenState, seenJoin;

    /** internet, steady: as in Account.Config. changed: something here is different now. */
    AccountPage(Account account, BooleanSupplier internet, LongSupplier steady, Runnable changed) {
        this.account = account;
        this.internet = internet;
        this.steady = steady;
        this.changed = changed;
        seenState = account.state();
        seenJoin = account.join().state;
        if (!account.unsavedCode().isEmpty()) {
            sheet = new SheetSteps("", account.unsavedCode(), true);
        }
        account.listen(this);
    }

    // The screen of the account

    void opened(Object by) {
        boolean open = owner != null;
        owner = by;
        // A join goes on without the page, see leaveJoin()
        if (!open && !seenJoin.isEmpty() && !seenJoin.equals("approved")) {
            step = seenState.equals("none") || seenJoin.equals("joined") ? "join" : "add";
        }
    }

    /** The person left it. Not when the activity only starts again. */
    void closed(Object by) {
        if (owner != by) {
            return;
        }
        owner = null;
        step = "";
        recovered = false;
        typed.clear();
        messages.removeIf(Message::question);
        leaveJoin();
    }

    /** False if the screen has nothing to go back to. */
    boolean back() {
        if (sheet != null) {
            if (!sheet.step.equals("words") && sheet.words != null) {
                goSheet(sheet.step.equals("check") ? "code" : "words");
            }
            return true;
        }
        if (step.isEmpty()) {
            return false;
        }
        // What is running goes on, and its end needs this step
        if (!account.busy() || seenJoin.equals("connecting")) {
            leave();
        }
        return true;
    }

    /** Changes when the screen shows something else, and not only news about the same. */
    String place() {
        return sheet != null ? "sheet " + sheet.step + sheet.wrong : step + " " + seenState + " " + seenJoin;
    }

    /** The control that gets the keys of a remote control or keyboard in a new place. Null for the first. */
    String first() {
        // The digits come at any moment, and a key that was meant for what was there before must not confirm them
        return step.equals("join") && seenJoin.equals("compare") ? "joinBack" : null;
    }

    /** Something runs, and the person has to wait. */
    boolean busy() {
        return account.busy() && sheet == null;
    }

    boolean joining() {
        return !seenJoin.isEmpty();
    }

    /** The time that is left has to be shown again each second. */
    boolean counts() {
        return seenJoin.equals("code");
    }

    private void go(String to) {
        recovered = false;
        step = to;
        changed.run();
    }

    private void leave() {
        if (step.equals("join") || step.equals("add") && !seenJoin.equals("approved")) {
            account.cancelJoin();
        }
        step = "";
        changed.run();
    }

    // What the person already agreed to goes on. The new device may still need the answer
    private void leaveJoin() {
        if (!seenJoin.isEmpty() && !seenJoin.equals("waiting") && !seenJoin.equals("approved")) {
            account.cancelJoin();
        }
    }

    // While something runs the state may be back in a moment
    private void leaveStep() {
        if (!account.busy() && !account.state().equals("member") && !step.equals("join") && !step.equals("recover")) {
            step = "";
        }
    }

    // What the account tells

    private void look() {
        if (!seenState.equals(account.state())) {
            seenState = account.state();
            leaveStep();
        }
        if (!seenJoin.equals(account.join().state)) {
            seenJoin = account.join().state;
            if (seenJoin.equals("code")) {
                codeSince = steady.getAsLong();
            }
            else if (seenJoin.isEmpty() && step.equals("add") && !account.busy()) {
                step = ""; // the time to answer the new device is over
            }
        }
        Sheet made = account.sheet();
        if (made != null && made != seenSheet) {
            sheet = new SheetSteps(made.words(), made.recoveryCode(), false);
        }
        seenSheet = made;
    }

    @Override
    public void changed() {
        look();
        if (sheet != null && !waits() && !seenState.equals("none") && !account.unsavedCode().equals(sheet.code)) {
            // The computers answered: another device has replaced this code, and has the newer sheet
            String savedAs = sheet.savedAs();
            closeSheet();
            say(texts -> texts.get(R.string.remote_ultra_account_sheet_outdated) + (savedAs.isEmpty() ? "" : "\n\n" + savedAs));
        }
        changed.run();
    }

    @Override
    public void finished(String code) {
        boolean lost = !newWordsInUse;
        newWordsInUse = true;
        if (!code.isEmpty() && !code.equals("cancelled") && !code.equals("removed")) { // the person did it, or removed() tells
            Function<Texts, String> problem = problem(code);
            say(texts -> problem.apply(texts) + (lost ? "\n\n" + texts.get(R.string.remote_ultra_account_new_words_lost) : ""));
        }

        typed.keySet().removeIf(field -> !field.endsWith("Code"));
        look();
        leaveStep();
        if (code.isEmpty() && (step.equals("recover") || step.equals("remove") || step.equals("words") || step.equals("merge"))) {
            recovered = step.equals("recover");
            step = "";
        }
        else if (!code.isEmpty() && step.equals("add") && account.join().state.isEmpty()) {
            step = ""; // there is no code to show
        }
        changed.run();
    }

    @Override
    public void removed() {
        closeSheet(); // the account's notices() tell the person. changed() follows
    }

    /** The line in the empty list of computers. */
    int invitation() {
        return seenState.equals("none") ? R.string.remote_ultra_account_line_none : R.string.remote_ultra_account_line_member;
    }

    /** Of the entry in the settings. */
    int summary() {
        return seenState.equals("none") ? R.string.remote_ultra_account_summary : R.string.remote_ultra_account_summary_member;
    }

    // The dialogs

    /** The one to show now, on any screen. Null if there is none, or the sheet comes first. */
    Message message() {
        if (sheet != null) {
            return null;
        }
        List<Notice> notices = account.notices();
        return !messages.isEmpty() ? messages.peek() : notices.isEmpty() ? null
                : new Message(texts -> noticeText(texts, notices.get(0)), false, yes -> account.noticed(notices.get(0)));
    }

    private void say(Function<Texts, String> text) {
        ask(text, false, yes -> {});
    }

    private void ask(Function<Texts, String> text, boolean question, Consumer<Boolean> closed) {
        Message[] message = new Message[1];
        message[0] = new Message(text, question, yes -> {
            messages.remove(message[0]);
            closed.accept(yes);
            changed.run();
        });
        messages.add(message[0]);
    }

    private static String noticeText(Texts texts, Notice notice) {
        if (notice.what().equals("removed")) {
            return texts.get(R.string.remote_ultra_account_removed);
        }
        if (notice.what().equals("used_code")) {
            return texts.get(R.string.remote_ultra_account_notice_used_code, notice.name());
        }
        return texts.get(notice.kind().equals("host") ? R.string.remote_ultra_account_notice_computer : R.string.remote_ultra_account_notice_device, notice.name()) +
                "\n\n" + texts.get(R.string.remote_ultra_account_notice_not_you);
    }

    private void askToLeave() {
        List<Device> devices = account.devices();
        boolean member = seenState.equals("member"), alone = devices.stream().noneMatch(device -> !device.self() && device.kind().equals("client"));
        List<Integer> parts = new ArrayList<>(List.of(R.string.remote_ultra_account_leave_question, R.string.remote_ultra_account_leave_access));
        if (member && !hasComputer(devices)) {
            parts.add(R.string.remote_ultra_account_leave_gone);
        }
        else if ((member || seenState.equals("maybe_removed")) && alone) {
            parts.add(R.string.remote_ultra_account_leave_only_client);
        }
        // One that doesn't know this device may have a newer list than this one
        if (account.hiddenUnconfirmed() || account.unconfirmed().stream().anyMatch(computer -> !computer.code().equals("unknown_sender"))) {
            parts.add(R.string.remote_ultra_account_leave_behind);
        }
        ask(texts -> {
            List<String> paragraphs = new ArrayList<>();
            for (int part : parts) {
                paragraphs.add(texts.get(part));
            }
            return String.join("\n\n", paragraphs);
        }, true, yes -> {
            if (yes) {
                account.leave();
            }
        });
        changed.run();
    }

    private Function<Texts, String> problem(String code) {
        if (code.equals("no_match")) {
            // conflictWith() also names computers that are removed already
            String computers = account.unconfirmed().stream().filter(computer -> computer.code().equals("conflict") && !computer.removed())
                    .map(Account.Unconfirmed::name).collect(Collectors.joining(", "));
            return texts -> texts.get(R.string.remote_ultra_account_no_match) +
                    (computers.isEmpty() ? "" : " " + texts.get(R.string.remote_ultra_account_no_match_sender, computers));
        }
        boolean none = account.state().equals("none");
        int id = switch (code) {
            case "bad_words" -> R.string.remote_ultra_account_bad_words;
            case "wrong_words" -> none ? R.string.remote_ultra_account_wrong_words_recovery : R.string.remote_ultra_account_wrong_words;
            case "bad_code" -> R.string.remote_ultra_account_bad_code;
            case "offline", "no_answer" -> R.string.remote_ultra_account_offline;
            case "limited" -> R.string.remote_ultra_account_limited;
            case "no_mailbox" -> R.string.remote_ultra_account_no_mailbox;
            case "internet_off" -> R.string.remote_ultra_account_internet_off;
            case "busy" -> R.string.remote_ultra_account_busy;
            case "joining" -> R.string.remote_ultra_account_joining;
            case "unavailable" -> R.string.remote_ultra_account_unavailable;
            case "damaged" -> R.string.remote_ultra_account_damaged_message;
            case "no_account" -> R.string.remote_ultra_account_no_account;
            case "has_account" -> R.string.remote_ultra_account_has_account;
            case "maybe_removed" -> R.string.remote_ultra_account_maybe_removed_message;
            case "rejoin" -> R.string.remote_ultra_account_rejoin_message;
            case "merge_first" -> R.string.remote_ultra_account_merge_first;
            case "list_changed" -> R.string.remote_ultra_account_list_changed;
            case "version_limit" -> R.string.remote_ultra_account_version_limit;
            case "this_device" -> R.string.remote_ultra_account_this_device_message;
            case "unknown_device" -> R.string.remote_ultra_account_unknown_device;
            case "too_large" -> R.string.remote_ultra_account_too_large;
            case "full" -> R.string.remote_ultra_account_full;
            case "newer_format" -> R.string.remote_ultra_account_newer_format;
            case "not_saved" -> R.string.remote_ultra_account_not_saved;
            case "no_memory" -> R.string.remote_ultra_account_no_memory;
            case "join_ended" -> R.string.remote_ultra_account_join_ended;
            case "nothing_to_merge" -> R.string.remote_ultra_account_nothing_to_merge;
            case "undecided" -> R.string.remote_ultra_account_undecided;
            case "refused", "malformed", "unreadable" -> R.string.remote_ultra_account_refused;
            default -> R.string.remote_ultra_account_other_problem;
        };
        return texts -> texts.get(id, code);
    }

    // The recovery sheet

    /** It comes before everything else. */
    boolean hasSheet() {
        return sheet != null;
    }

    /** For a file or paper. */
    String sheetText(Texts texts, String product, String date) {
        return texts.get(R.string.remote_ultra_account_sheet_title, product) + "\n" + date + "\n\n" + sheet.code + "\n\n" +
                texts.get(R.string.remote_ultra_account_sheet_use) + "\n\n" + texts.get(R.string.remote_ultra_account_sheet_keep) + "\n";
    }

    void sheetSaved(String address, String name) {
        if (sheet != null) {
            sheet.notSaved = false;
            sheet.files.put(address, name);
            changed.run();
        }
    }

    /** lost: the address of the file that is gone, maybe with an older copy of the sheet. Null if there is none. */
    void sheetNotSaved(String lost) {
        if (sheet != null) {
            sheet.notSaved = true;
            sheet.files.remove(lost);
            changed.run();
        }
    }

    private void goSheet(String to) {
        sheet.wrong = 0;
        sheet.step = to;
        changed.run();
    }

    private void closeSheet() {
        sheet = null;
        typed.clear();
    }

    // New words count only once the person has them
    boolean waits() {
        return sheet != null && sheet.words != null && account.busy();
    }

    private void checkSheet() {
        for (int i = 0; i < 2; i++) {
            if (!typed("word" + i).trim().toLowerCase(Locale.ROOT).equals(sheet.words[sheet.asked[i]])) {
                sheet.wrong++;
                changed.run();
                return;
            }
        }
        keepSheet();
    }

    private void keepSheet() {
        newWordsInUse = !waits();
        closeSheet();
        account.confirmWords(true); // does nothing if none wait for it
        account.confirmSheet();
        changed.run(); // while the new words are put in place the account tells nothing
    }

    private void cancelSheet() {
        String savedAs = sheet.savedAs();
        closeSheet();
        say(texts -> texts.get(R.string.remote_ultra_account_words_cancelled) +
                (savedAs.isEmpty() ? "" : "\n\n" + texts.get(R.string.remote_ultra_account_delete_file) + "\n" + savedAs));
        account.confirmWords(false);
    }

    /** After waits(), when Android has ended the app: the person may have the new words on paper. */
    void newWordsLost() {
        if (sheet == null && !account.busy()) {
            say(texts -> texts.get(R.string.remote_ultra_account_words_cancelled));
        }
    }

    // Android ends apps in the background, maybe before the words were on paper. Without another device this account has nothing to lose
    private boolean canStartAgain() {
        return sheet.again && account.state().equals("member") && account.devices().size() == 1 && account.unconfirmed().isEmpty();
    }

    private void startAgain() {
        closeSheet();
        account.leave();
        account.create();
    }

    // What is on the screen

    /** save, print: of the recovery sheet. print: null where nothing prints. */
    List<Item> items(Texts texts, Runnable save, Runnable print) {
        Items items = new Items(texts);
        if (sheet != null) {
            addSheet(items, save, print);
        }
        else {
            if (!newWordsInUse) {
                items.text(R.string.remote_ultra_account_old_words_valid);
            }
            switch (step) {
                case "add" -> add(items);
                case "join" -> join(items);
                case "recover" -> recover(items);
                case "remove" -> remove(items);
                case "words" -> newWords(items);
                case "merge" -> merge(items);
                default -> overview(items);
            }
        }
        // No field keeps what it had
        typed.keySet().removeIf(id -> items.list.stream().noneMatch(item -> item.isField() && item.id.equals(id)));
        return items.list;
    }

    private final class Items {
        final List<Item> list = new ArrayList<>();
        final Texts texts;
        final boolean ready = !account.busy() || sheet != null;

        Items(Texts texts) {
            this.texts = texts;
        }

        void show(Kind kind, String id, String text, String spoken) {
            list.add(new Item(kind, id, text, spoken, true, null, null, null));
        }

        void heading(int text, Object... values) {
            show(Kind.HEADING, "heading " + text, texts.get(text, values), null);
        }

        void text(int text, Object... values) {
            show(Kind.TEXT, "text " + text, texts.get(text, values), null);
        }

        void field(String id, int label, Runnable entered) {
            list.add(new Item(Kind.FIELD, id, texts.get(label), null, ready, entered, null, null));
        }

        void codeField(String id, String label, Runnable entered) {
            list.add(new Item(Kind.CODE_FIELD, id, label, null, ready, entered, null, null));
        }

        void main(String id, int text, Runnable action) {
            list.add(new Item(Kind.MAIN_BUTTON, id, texts.get(text), null, ready, action, null, null));
        }

        void button(String id, int text, Runnable action) {
            list.add(new Item(Kind.BUTTON, id, texts.get(text), null, ready, action, null, null));
        }

        /** name: what it is about, as there is one for each. */
        void button(String id, int text, String name, Runnable action) {
            list.add(new Item(Kind.BUTTON, id, texts.get(text), texts.get(text) + " " + name, ready, action, null, null));
        }
    }

    private String typed(String field) {
        return typed.getOrDefault(field, "");
    }

    private static boolean hasComputer(List<Device> devices) {
        return devices.stream().anyMatch(device -> device.kind().equals("host"));
    }

    private void overview(Items items) {
        switch (seenState) {
            case "none" -> {
                internetIsOff(items);
                items.heading(R.string.remote_ultra_account_intro_heading);
                items.text(R.string.remote_ultra_account_intro);
                items.text(R.string.remote_ultra_account_intro_optional);
                items.main("create", R.string.remote_ultra_account_create, account::create);
                items.button("join", R.string.remote_ultra_account_join, () -> go("join"));
                items.button("recover", R.string.remote_ultra_account_lost_devices, () -> go("recover"));
            }
            case "damaged" -> {
                items.heading(R.string.remote_ultra_account_damaged_heading);
                items.text(R.string.remote_ultra_account_damaged);
                items.main("leaveBroken", R.string.remote_ultra_account_leave, this::askToLeave);
            }
            case "rejoin" -> {
                items.heading(R.string.remote_ultra_account_rejoin_heading);
                items.text(R.string.remote_ultra_account_rejoin);
                items.main("leaveBroken", R.string.remote_ultra_account_leave, this::askToLeave);
            }
            case "maybe_removed" -> {
                items.heading(R.string.remote_ultra_account_maybe_removed_heading);
                items.text(R.string.remote_ultra_account_maybe_removed, account.doubtedBy());
                items.text(R.string.remote_ultra_account_maybe_removed_only, account.doubtedBy());
                items.button("leaveBroken", R.string.remote_ultra_account_leave, this::askToLeave);
            }
            default -> member(items);
        }
    }

    private void internetIsOff(Items items) {
        if (!internet.getAsBoolean()) {
            items.text(R.string.remote_ultra_account_internet_is_off);
        }
    }

    private void member(Items items) {
        List<Device> devices = account.devices();
        internetIsOff(items);
        if (recovered) {
            items.text(R.string.remote_ultra_account_recovered);
        }
        if (!hasComputer(devices)) {
            items.text(R.string.remote_ultra_account_first_computer);
        }
        items.main("add", R.string.remote_ultra_account_add, () -> {
            go("add");
            account.showCode();
        });
        items.button("words", R.string.remote_ultra_account_new_words, () -> go("words"));
        items.button("leave", R.string.remote_ultra_account_leave, this::askToLeave);

        if (account.conflict()) {
            items.heading(R.string.remote_ultra_account_conflict_heading);
            items.text(R.string.remote_ultra_account_conflict);
            items.text(R.string.remote_ultra_account_conflict_on, String.join(", ", account.conflictWith()));
            items.button("merge", R.string.remote_ultra_account_compare, () -> go("merge"));
        }

        items.heading(R.string.remote_ultra_account_devices);
        for (Device device : devices) {
            String name = device.name().isEmpty() ? items.texts.get(R.string.remote_ultra_account_no_name) : device.name();
            items.show(Kind.NAME, "name " + device.key(), name, null);
            items.show(Kind.TEXT, "kind " + device.key(), items.texts.get(device.self() ? R.string.remote_ultra_account_this_device
                    : device.kind().equals("client") ? R.string.remote_ultra_account_device_client
                    : !device.kind().equals("host") ? R.string.remote_ultra_account_device_unknown
                    : device.confirmed() ? R.string.remote_ultra_account_device_up_to_date : R.string.remote_ultra_account_device_behind), null);
            if (device.otherCertificate()) {
                items.show(Kind.TEXT, "other " + device.key(), items.texts.get(R.string.remote_ultra_account_other_certificate), null);
            }
            if (!device.self()) {
                items.button("remove " + device.key(), R.string.remote_ultra_account_remove, name, () -> {
                    removing = device;
                    go("remove");
                });
            }
        }

        List<Unconfirmed> behind = account.unconfirmed();
        if (!behind.isEmpty()) {
            items.heading(R.string.remote_ultra_account_behind_heading);
        }
        for (Unconfirmed computer : behind) {
            int problem = hostProblem(computer.code(), computer.removed());
            items.show(Kind.TEXT, "behind " + computer.key(), items.texts.get(computer.removed() ? R.string.remote_ultra_account_behind_removed
                    : R.string.remote_ultra_account_behind, computer.name()) + (problem == 0 ? "" : " " + items.texts.get(problem)), null);
            if (computer.removed()) {
                items.button("hide " + computer.key(), R.string.remote_ultra_account_hide, computer.name(), () -> account.dismiss(computer.key()));
            }
        }
    }

    /** Why a computer doesn't have the newest list. 0 if there is nothing to say. */
    private static int hostProblem(String code, boolean removed) {
        return switch (code) {
            case "", "accepted", "same", "current", "ring_ok", "older", "replay", "busy" -> removed ? 0 : R.string.remote_ultra_account_host_tries_again;
            case "offline", "no_answer" -> R.string.remote_ultra_account_host_off;
            case "limited", "no_mailbox" -> R.string.remote_ultra_account_host_no_server;
            case "clock" -> R.string.remote_ultra_account_host_clock;
            case "newer_format", "unknown_type" -> R.string.remote_ultra_account_host_version;
            case "not_allowed" -> R.string.remote_ultra_account_host_not_allowed;
            case "unknown_sender" -> removed ? R.string.remote_ultra_account_host_unknown_leave : R.string.remote_ultra_account_host_unknown_look;
            case "conflict" -> R.string.remote_ultra_account_host_conflict;
            default -> removed ? R.string.remote_ultra_account_host_leave_too : R.string.remote_ultra_account_host_add_again;
        };
    }

    /** Adding another device. */
    private void add(Items items) {
        Join join = account.join();
        boolean host = join.kind.equals("host");
        items.heading(R.string.remote_ultra_account_add);
        if (join.unreached && (seenJoin.equals("code") || seenJoin.equals("compare"))) {
            // Before the code is used. A computer that joins now may let in what was removed elsewhere
            items.text(R.string.remote_ultra_account_unreached);
        }
        switch (seenJoin) {
            case "connecting" -> items.text(R.string.remote_ultra_account_getting_code);
            case "code" -> {
                long left = Math.max(0, AccountFormat.JOIN_SECONDS - (steady.getAsLong() - codeSince));
                items.text(R.string.remote_ultra_account_show_code);
                items.show(Kind.CODE, "code", join.code, spelled(join.code));
                items.text(R.string.remote_ultra_account_code_valid, String.format(Locale.ROOT, "%d:%02d", left / 60, left % 60));
            }
            case "opening" -> items.text(R.string.remote_ultra_account_code_used);
            case "compare" -> {
                items.text(host ? R.string.remote_ultra_account_computer_wants : R.string.remote_ultra_account_device_wants, join.name);
                digits(items, join);
                if (!join.replaces.isEmpty()) {
                    items.text(R.string.remote_ultra_account_replaces, join.replaces);
                }
                items.text(R.string.remote_ultra_account_compare_digits);
                Runnable approve = () -> account.approve(typed("approveWords"));
                items.field("approveWords", R.string.remote_ultra_account_five_words, approve);
                items.main("approve", R.string.remote_ultra_account_same_add, approve);
            }
            case "approved" -> items.text(join.adding ? R.string.remote_ultra_account_being_added
                    : host ? R.string.remote_ultra_account_computer_added : R.string.remote_ultra_account_device_added, join.name);
            case "failed" -> {
                failure(items, join);
                items.main("newCode", R.string.remote_ultra_account_new_code, account::showCode);
            }
        }
        int text = seenJoin.equals("approved") ? R.string.remote_ultra_account_done : seenJoin.equals("failed") ? R.string.remote_ultra_account_back : R.string.remote_ultra_account_cancel;
        items.list.add(new Item(Kind.BUTTON, "addBack", items.texts.get(text), null, items.ready || seenJoin.equals("connecting"), this::leave, null, null));
    }

    /** Adding this device. */
    private void join(Items items) {
        Join join = account.join();
        items.heading(R.string.remote_ultra_account_join_heading);
        switch (seenJoin) {
            case "" -> {
                Runnable enter = () -> account.enterCode(typed("joinCode"));
                items.text(R.string.remote_ultra_account_enter_code);
                items.codeField("joinCode", items.texts.get(R.string.remote_ultra_account_code_hint, "7KQM-4XWT-9RBC-2HNP-VD5E"), enter);
                items.main("enterCode", R.string.remote_ultra_account_continue, enter);
            }
            case "looking" -> items.text(R.string.remote_ultra_account_looking);
            case "compare" -> {
                items.text(R.string.remote_ultra_account_same_digits);
                digits(items, join);
                items.text(R.string.remote_ultra_account_not_same);
                items.main("confirmDigits", R.string.remote_ultra_account_same, account::confirmDigits);
            }
            case "waiting" -> items.text(R.string.remote_ultra_account_type_on_other);
            case "joined" -> items.text(R.string.remote_ultra_account_joined);
            case "failed" -> {
                failure(items, join);
                items.main("tryAgain", R.string.remote_ultra_account_other_code, account::cancelJoin);
            }
        }
        items.button("joinBack", seenJoin.equals("joined") ? R.string.remote_ultra_account_done : seenJoin.equals("failed") ? R.string.remote_ultra_account_back
                : R.string.remote_ultra_account_cancel, this::leave);
    }

    private static void digits(Items items, Join join) {
        items.show(Kind.DIGITS, "digits", join.digits.substring(0, 3) + " " + join.digits.substring(3), spelled(join.digits));
    }

    /** One letter at a time. */
    static String spelled(String code) {
        return code.replace("-", ",").replaceAll("(?=.)", " ").trim();
    }

    private void failure(Items items, Join join) {
        switch (join.reason) {
            case "expired" -> items.text(R.string.remote_ultra_account_join_expired);
            case "interrupted" -> items.text(step.equals("join") ? R.string.remote_ultra_account_join_interrupted_here : R.string.remote_ultra_account_join_interrupted);
            case "check_device" -> items.text(R.string.remote_ultra_account_join_check_device, join.name);
            case "account_changed" -> items.text(R.string.remote_ultra_account_join_account_changed);
            case "used_key" -> items.text(R.string.remote_ultra_account_join_used_key);
            case "nobody" -> items.text(R.string.remote_ultra_account_join_nobody);
            case "no_answer" -> items.text(R.string.remote_ultra_account_join_no_answer);
            case "no_mailbox" -> items.text(R.string.remote_ultra_account_no_mailbox);
            case "not_saved" -> items.text(R.string.remote_ultra_account_join_not_saved);
            default -> items.text(R.string.remote_ultra_account_join_other_problem, join.reason);
        }
    }

    private void recover(Items items) {
        Runnable recover = () -> account.recover(typed("recoverCode"), typed("recoverWords"));
        items.heading(R.string.remote_ultra_account_recover_heading);
        items.text(R.string.remote_ultra_account_recover);
        items.codeField("recoverCode", items.texts.get(R.string.remote_ultra_account_recovery_code), null);
        items.field("recoverWords", R.string.remote_ultra_account_five_words, recover);
        items.main("recoverNow", R.string.remote_ultra_account_recover_now, recover);
        items.button("back", R.string.remote_ultra_account_cancel, this::leave);
    }

    private void remove(Items items) {
        Runnable remove = () -> account.remove(removing.key(), typed("removeWords"));
        items.heading(R.string.remote_ultra_account_remove_heading, removing.name());
        items.text(removing.kind().equals("host") ? R.string.remote_ultra_account_remove_computer : R.string.remote_ultra_account_remove_device);
        items.text(R.string.remote_ultra_account_remove_words);
        items.field("removeWords", R.string.remote_ultra_account_five_words, remove);
        items.main("removeNow", R.string.remote_ultra_account_remove, remove);
        items.button("back", R.string.remote_ultra_account_cancel, this::leave);
    }

    private void newWords(Items items) {
        Runnable change = () -> account.changeWords(typed("oldWords"));
        items.heading(R.string.remote_ultra_account_new_words);
        items.text(R.string.remote_ultra_account_new_words_why);
        items.field("oldWords", R.string.remote_ultra_account_words_now, change);
        items.main("wordsNow", R.string.remote_ultra_account_continue, change);
        items.button("back", R.string.remote_ultra_account_cancel, this::leave);
    }

    /** Two edits at once. */
    private void merge(Items items) {
        Runnable merge = () -> account.merge(typed("mergeWords"), typed("theirWords"));
        List<Question> questions = account.questions();
        items.heading(R.string.remote_ultra_account_compare);
        items.text(questions.isEmpty() ? R.string.remote_ultra_account_merge_words : R.string.remote_ultra_account_merge_answer);
        for (Question question : questions) {
            String text = !question.replaces().isEmpty() ? items.texts.get(R.string.remote_ultra_account_question_replaces, question.name(), question.replaces())
                    : items.texts.get(!question.added() ? R.string.remote_ultra_account_question_removed
                    : question.kind().equals("host") ? R.string.remote_ultra_account_question_computer : R.string.remote_ultra_account_question_device, question.name());
            items.list.add(new Item(Kind.QUESTION, "keep " + question.key(), text, question.name(), items.ready, null, question.stays(),
                    stays -> account.answer(question.key(), stays)));
        }
        items.field("mergeWords", R.string.remote_ultra_account_words_here, null);
        items.field("theirWords", R.string.remote_ultra_account_words_there, merge);
        items.main("mergeNow", R.string.remote_ultra_account_continue, merge);
        items.button("back", R.string.remote_ultra_account_cancel, this::leave);
    }

    private void addSheet(Items items, Runnable save, Runnable print) {
        switch (sheet.step) {
            case "words" -> {
                items.heading(R.string.remote_ultra_account_five_words);
                items.text(R.string.remote_ultra_account_write_words);
                for (int i = 0; i < sheet.words.length; i++) {
                    items.show(Kind.WORD, "word " + i, i + 1 + ".  " + sheet.words[i], null);
                }
                if (waits()) {
                    items.text(R.string.remote_ultra_account_old_words_valid);
                }
                items.main("wordsNext", R.string.remote_ultra_account_wrote_them_down, () -> goSheet("code"));
                if (waits()) {
                    items.button("sheetCancel", R.string.remote_ultra_account_cancel, this::cancelSheet);
                }
            }
            case "code" -> {
                items.heading(R.string.remote_ultra_account_your_recovery_code);
                if (sheet.again) {
                    items.text(canStartAgain() ? R.string.remote_ultra_account_sheet_again_alone : R.string.remote_ultra_account_sheet_again);
                }
                items.text(R.string.remote_ultra_account_code_use);
                items.show(Kind.CODE, "recoveryCode", sheet.code, spelled(sheet.code));
                items.text(R.string.remote_ultra_account_code_keep);
                if (account.devices().size() > 1 || !account.unconfirmed().isEmpty()) {
                    items.text(R.string.remote_ultra_account_code_replaces);
                }
                if (!sheet.files.isEmpty()) {
                    items.show(Kind.TEXT, "savedAs", items.texts.get(R.string.remote_ultra_account_saved) + " " + sheet.savedAs(), null);
                    items.text(R.string.remote_ultra_account_saved_what_next);
                }
                if (sheet.notSaved) {
                    items.text(R.string.remote_ultra_account_file_not_saved);
                }
                if (print != null) {
                    items.button("print", R.string.remote_ultra_account_print, print);
                }
                items.button("save", R.string.remote_ultra_account_save_file, save);
                items.main("codeNext", R.string.remote_ultra_account_have_code, () -> {
                    if (sheet.words != null) {
                        goSheet("check");
                    }
                    else {
                        keepSheet();
                    }
                });
                if (canStartAgain()) {
                    items.button("startAgain", R.string.remote_ultra_account_start_again, this::startAgain);
                }
                if (sheet.words != null) {
                    items.button("sheetBack", R.string.remote_ultra_account_back, () -> goSheet("words"));
                }
            }
            default -> {
                items.heading(R.string.remote_ultra_account_check_paper);
                items.text(R.string.remote_ultra_account_type_two_words);
                if (sheet.wrong > 0) {
                    items.text(R.string.remote_ultra_account_check_wrong);
                }
                if (waits()) {
                    items.text(R.string.remote_ultra_account_old_words_valid);
                }
                for (int i = 0; i < 2; i++) {
                    items.list.add(new Item(Kind.FIELD, "word" + i, items.texts.get(R.string.remote_ultra_account_word, sheet.asked[i] + 1), null, true,
                            i == 0 ? null : this::checkSheet, null, null));
                }
                items.main("check", R.string.remote_ultra_account_finish, this::checkSheet);
                items.button("sheetBack", R.string.remote_ultra_account_back, () -> goSheet("code"));
            }
        }
    }
}
