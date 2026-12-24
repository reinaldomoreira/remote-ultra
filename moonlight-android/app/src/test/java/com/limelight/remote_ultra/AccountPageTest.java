package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import com.limelight.R;
import com.limelight.remote_ultra.AccountPage.Item;
import com.limelight.remote_ultra.AccountPage.Kind;
import com.limelight.remote_ultra.AccountPage.Message;

import org.junit.Before;
import org.junit.Test;
import org.w3c.dom.Element;
import org.w3c.dom.NodeList;

import java.io.File;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import javax.xml.parsers.DocumentBuilderFactory;

/** What the screens of the account show and do, with the logic behind them, and other devices in this process. */
public class AccountPageTest {
    private static final String OTHER_WORDS = "river candy oxygen salute jungle";

    private final Json lists = AccountVectors.read("list");
    private final FakeMailbox mailbox = new FakeMailbox();
    private final AccountPeer laptop = peer("laptop"), phone = peer("phone");
    private final Map<Integer, String> texts = new HashMap<>();
    private AccountPage page; // of the laptop
    private boolean internet = true;
    private String words = "";

    @Before
    public void openPage() throws Exception {
        NodeList english = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(new File("src/main/res/values/remote_ultra_account.xml"))
                .getElementsByTagName("string");
        for (int i = 0; i < english.getLength(); i++) {
            Element text = (Element) english.item(i);
            Field id = R.string.class.getField(text.getAttribute("name"));
            texts.put(id.getInt(null), text.getTextContent().replace("\\", ""));
        }
        open();
    }

    private AccountPeer peer(String name) {
        return new AccountPeer(mailbox, name, AccountPeer.certificateOf(lists, name), () -> internet);
    }

    private void open() {
        page = new AccountPage(laptop.account, () -> internet, () -> mailbox.loop.nowMs / 1000, () -> {});
        page.opened(this);
    }

    /** Android ended the app, and the person starts it again. */
    private void restart() {
        laptop.restart();
        open();
    }

    private String text(int id, Object... values) {
        return values.length == 0 ? texts.get(id) : String.format(texts.get(id), values);
    }

    private List<Item> items() {
        return page.items(this::text, () -> {}, null);
    }

    private Item item(String id) {
        for (Item item : items()) {
            if (item.id().equals(id)) {
                return item;
            }
        }
        return null;
    }

    private boolean shows(int id, Object... values) {
        for (Item item : items()) {
            if (item.text().equals(text(id, values))) {
                return true;
            }
        }
        return false;
    }

    private void press(String id) {
        Item button = item(id);
        assertTrue(id, button != null && button.enabled());
        button.action().run();
        mailbox.loop.settle();
    }

    private void type(String id, String text) {
        assertTrue(id, item(id).isField());
        page.typed.put(id, text);
    }

    private String message() {
        Message message = page.message();
        return message == null ? "" : message.text().apply(this::text);
    }

    /** Closes the dialog. */
    private void answer(boolean yes) {
        page.message().closed().accept(yes);
        mailbox.loop.settle();
    }

    /** Through the sheet that is on the screen. */
    private void keepSheet() {
        if (item("wordsNext") != null) {
            StringBuilder shown = new StringBuilder();
            for (int i = 0; i < 5; i++) {
                shown.append(item("word " + i).text().substring(4)).append(i < 4 ? " " : "");
            }
            words = shown.toString();
            press("wordsNext");
            press("codeNext");
            typeAsked(words);
            press("check");
        }
        else {
            press("codeNext");
        }
        assertFalse(page.hasSheet());
    }

    /** The two words that the page asks for. */
    private void typeAsked(String from) {
        for (int i = 0; i < 2; i++) {
            String label = item("word" + i).text();
            type("word" + i, from.split(" ")[label.charAt(label.length() - 1) - '1']);
        }
    }

    private void create() {
        press("create");
        keepSheet();
    }

    private void addPhone() {
        press("add");
        phone.account.enterCode(item("code").text());
        mailbox.loop.advance(4);
        phone.account.confirmDigits();
        type("approveWords", words);
        press("approve");
        mailbox.loop.advance(4);
        assertEquals("member", phone.account.state());
        press("addBack");
    }

    private FakeMailbox.Host addHost(String name) {
        FakeMailbox.Host host = mailbox.new Host(name, AccountPeer.certificateOf(lists, name));
        press("add");
        AccountPeer.HostJoin join = new AccountPeer.HostJoin(mailbox, host, item("code").text());
        type("approveWords", words);
        press("approve");
        join.complete();
        press("addBack");
        laptop.refresh();
        return host;
    }

    private String keyOf(String name) {
        for (Account.Device device : laptop.account.devices()) {
            if (device.name().equals(name)) {
                return device.key();
            }
        }
        return "";
    }

    // Creating, and the sheet

    @Test
    public void newAccount_asksForTwoOfTheWords() {
        assertTrue(shows(R.string.remote_ultra_account_intro));
        press("create");
        assertTrue(page.hasSheet());

        keepSheet();

        assertEquals("", laptop.account.unsavedCode());
        assertNull(laptop.account.sheet());
        assertTrue(shows(R.string.remote_ultra_account_first_computer));
        assertEquals("", message());
    }

    @Test
    public void newAccount_showsNothingBeforeTheWords() {
        List<String> places = new ArrayList<>();
        page = new AccountPage(laptop.account, () -> internet, () -> mailbox.loop.nowMs / 1000, () -> places.add(page.place()));

        press("create");

        assertEquals(List.of(), places.stream().filter(place -> place.contains("member")).toList());
        assertTrue(page.hasSheet());
    }

    @Test
    public void wrongWordOnThePaper_keepsTheSheet() {
        press("create");
        press("wordsNext");
        press("codeNext");
        typeAsked(OTHER_WORDS);

        press("check");

        assertTrue(shows(R.string.remote_ultra_account_check_wrong));
        assertNotEquals("", laptop.account.unsavedCode());
        assertTrue(page.back());
        assertNull(item("check"));
        assertTrue(page.back());
        assertEquals(Kind.WORD, item("word 0").kind());
        assertTrue(page.back()); // it doesn't go away
        assertTrue(page.hasSheet());
    }

    @Test
    public void appEndedBeforeTheWordsWereKept_offersNewOnes() {
        press("create");
        String code = laptop.account.unsavedCode();
        restart();

        assertTrue(shows(R.string.remote_ultra_account_sheet_again_alone));
        assertEquals(code, item("recoveryCode").text());
        press("startAgain");

        assertNotEquals(code, laptop.account.unsavedCode());
        keepSheet();
        assertEquals("member", laptop.account.state());
        assertEquals(1, laptop.account.devices().size());
    }

    @Test
    public void appEndedBeforeTheCodeWasKept_showsItAgain() {
        press("create");
        restart();

        press("codeNext");

        assertEquals("", laptop.account.unsavedCode());
        restart();
        assertFalse(page.hasSheet());
    }

    @Test
    public void accountOnAnotherDevice_isNotStartedAgain() {
        create();
        addHost("desk");
        addPhone();
        press("remove " + keyOf("desk"));
        type("removeWords", words);
        press("removeNow");
        restart();

        assertTrue(shows(R.string.remote_ultra_account_sheet_again));
        assertNull(item("startAgain"));
    }

    @Test
    public void accountOnARemovedComputer_isNotStartedAgain() {
        create();
        FakeMailbox.Host desk = addHost("desk");
        desk.setOnline(false);
        press("remove " + desk.key());
        type("removeWords", words);
        press("removeNow");
        restart();

        assertTrue(shows(R.string.remote_ultra_account_sheet_again));
        assertNull(item("startAgain"));
    }

    @Test
    public void appEndedWhileNewWordsWaited_saysThatTheyAreNotValid() {
        create();
        press("words");
        type("oldWords", words);
        assertFalse(page.waits());
        press("wordsNow");
        assertTrue(page.waits());
        restart();

        page.newWordsLost();

        assertEquals(text(R.string.remote_ultra_account_words_cancelled), message());
    }

    @Test
    public void codeReplacedByAnotherDevice_isTakenAway() {
        create();
        addHost("desk");
        FakeMailbox.Host attic = addHost("attic");
        addPhone();
        press("remove " + attic.key());
        type("removeWords", words);
        press("removeNow");
        restart(); // with the sheet on the screen
        page.sheetSaved("a", "sheet.txt");
        phone.refresh();
        phone.account.changeWords(words);
        mailbox.loop.settle();
        phone.account.confirmWords(true);
        mailbox.loop.settle();

        laptop.refresh();

        assertFalse(page.hasSheet());
        assertEquals(text(R.string.remote_ultra_account_sheet_outdated) + "\n\nsheet.txt", message());
    }

    @Test
    public void newCodeReplacedByAnotherDevice_isTakenAway() {
        create();
        addHost("desk");
        FakeMailbox.Host attic = addHost("attic");
        addPhone();
        press("remove " + attic.key());
        type("removeWords", words);
        press("removeNow");
        laptop.refresh();
        assertTrue(page.hasSheet());
        phone.refresh();
        phone.account.changeWords(words);
        mailbox.loop.settle();
        phone.account.confirmWords(true);
        mailbox.loop.settle();

        laptop.refresh();

        assertFalse(page.hasSheet());
        assertEquals(text(R.string.remote_ultra_account_sheet_outdated), message());
    }

    @Test
    public void newWordsThatWait_stayOnTheScreen() {
        create();
        addHost("desk");
        press("words");
        type("oldWords", words);
        press("wordsNow");

        laptop.refresh();

        assertTrue(page.waits());
        assertEquals("", message());
    }

    @Test
    public void oldWords_areToBeKeptUntilTheNewOnesAreValid() {
        create();
        List<Boolean> seen = new ArrayList<>(); // whether the text is there, each time that the screen changes
        page = new AccountPage(laptop.account, () -> internet, () -> mailbox.loop.nowMs / 1000,
                () -> seen.add(shows(R.string.remote_ultra_account_old_words_valid)));
        page.opened(this);
        press("words");
        type("oldWords", words);
        press("wordsNow");
        press("wordsNext");
        press("codeNext");
        assertTrue(shows(R.string.remote_ultra_account_old_words_valid));
        typeAsked(laptop.account.sheet().words());
        seen.clear();

        item("check").action().run(); // and the account is at work

        assertTrue(page.busy());
        assertEquals(List.of(true), seen);
        mailbox.loop.settle();
        assertTrue(shows(R.string.remote_ultra_account_devices));
        assertFalse(shows(R.string.remote_ultra_account_old_words_valid));
    }

    @Test
    public void savedSheet_saysWhereItIs() {
        press("create");
        press("wordsNext");

        page.sheetNotSaved(null);
        assertTrue(shows(R.string.remote_ultra_account_file_not_saved));
        page.sheetSaved("a", "sheet.txt");

        assertFalse(shows(R.string.remote_ultra_account_file_not_saved));
        page.sheetSaved("b", "et.txt");
        page.sheetNotSaved(null);
        assertEquals("Saved: sheet.txt, et.txt", item("savedAs").text());
        String sheet = page.sheetText(this::text, "Remote Ultra", "24 December");
        assertTrue(sheet, sheet.startsWith("Remote Ultra: recovery code of your account\n24 December\n\n" + laptop.account.unsavedCode() + "\n\n"));
        assertFalse(sheet.contains(laptop.account.sheet().words()));
    }

    @Test
    public void savedSheetThatIsLost_isNotCalledSaved() {
        press("create");
        press("wordsNext");
        page.sheetSaved("a", "sheet.txt");
        page.sheetSaved("b", "sheet.txt");

        page.sheetNotSaved("a"); // the second time over the same file

        assertTrue(shows(R.string.remote_ultra_account_file_not_saved));
        assertEquals("Saved: sheet.txt", item("savedAs").text());
        page.sheetNotSaved("b");
        assertNull(item("savedAs"));
    }

    // Adding

    @Test
    public void device_isAddedWhenTheDigitsAreTheSame() {
        create();
        press("add");
        String code = item("code").text();
        assertEquals(code, item("code").spoken().replace(" ", "").replace(",", "-"));

        phone.account.enterCode(code);
        mailbox.loop.advance(4);
        assertTrue(shows(R.string.remote_ultra_account_device_wants, "phone"));
        assertEquals(phone.account.join().digits, item("digits").text().replace(" ", ""));
        type("approveWords", words);
        press("approve");

        assertTrue(shows(R.string.remote_ultra_account_device_added, "phone"));
        press("addBack");
        assertTrue(shows(R.string.remote_ultra_account_device_client));
    }

    @Test
    public void wrongWords_keepTheJoin() {
        create();
        press("add");
        phone.account.enterCode(item("code").text());
        mailbox.loop.advance(4);
        type("approveWords", OTHER_WORDS);

        press("approve");

        assertEquals(text(R.string.remote_ultra_account_wrong_words), message());
        answer(true);
        assertEquals("", message());
        assertEquals("", page.typed.getOrDefault("approveWords", ""));
        assertTrue(shows(R.string.remote_ultra_account_device_wants, "phone"));
    }

    @Test
    public void code_countsDownAndEnds() {
        create();
        press("add");
        assertTrue(page.counts());
        assertTrue(shows(R.string.remote_ultra_account_code_valid, "10:00"));
        mailbox.loop.advance(55);
        assertTrue(shows(R.string.remote_ultra_account_code_valid, "9:05"));

        mailbox.loop.advance(600);

        assertTrue(shows(R.string.remote_ultra_account_join_expired));
        press("newCode");
        assertTrue(shows(R.string.remote_ultra_account_code_valid, "10:00"));
    }

    @Test
    public void codeWithoutTheInternet_saysSo() {
        create();
        internet = false;
        assertTrue(shows(R.string.remote_ultra_account_internet_is_off));

        press("add");

        assertEquals(text(R.string.remote_ultra_account_internet_off), message());
        assertTrue(shows(R.string.remote_ultra_account_devices)); // there is no code to show
    }

    // Joining

    /** As far as the digits, which this returns. */
    private String joinPhone() {
        phone.account.create();
        mailbox.loop.settle();
        words = phone.account.sheet().words();
        phone.account.confirmSheet();
        phone.account.showCode();
        mailbox.loop.settle();
        press("join");
        type("joinCode", phone.account.join().code);
        press("enterCode");
        mailbox.loop.advance(4);
        return item("digits").text().replace(" ", "");
    }

    @Test
    public void thisDevice_joins() {
        String digits = joinPhone();
        assertEquals(phone.account.join().digits, digits);
        assertEquals("joinBack", page.first());

        press("confirmDigits");
        assertTrue(shows(R.string.remote_ultra_account_type_on_other));
        phone.account.approve(words);
        mailbox.loop.advance(4);

        assertTrue(shows(R.string.remote_ultra_account_joined));
        press("joinBack");
        assertTrue(shows(R.string.remote_ultra_account_devices));
    }

    @Test
    public void leavingThePage_endsAJoinThatNobodyConfirmed() {
        joinPhone();

        page.closed(this);

        assertEquals("", laptop.account.join().state);
        page.opened(this);
        assertTrue(shows(R.string.remote_ultra_account_intro));
    }

    @Test
    public void leavingThePage_keepsAConfirmedJoin() {
        joinPhone();
        press("confirmDigits");

        page.closed(this);
        page.opened(this);

        assertTrue(shows(R.string.remote_ultra_account_type_on_other));
        phone.account.approve(words);
        mailbox.loop.advance(4);
        assertEquals("member", laptop.account.state());
    }

    @Test
    public void anotherActivity_findsTheJoinAndWhatWasTyped() {
        create();
        press("add");
        phone.account.enterCode(item("code").text());
        mailbox.loop.advance(4);
        type("approveWords", "river can");
        Object next = new Object();

        page.opened(next); // the phone turned
        page.closed(this);

        assertTrue(shows(R.string.remote_ultra_account_device_wants, "phone"));
        assertEquals("river can", page.typed.get("approveWords"));
        page.closed(next);
        assertTrue(page.typed.isEmpty());
    }

    @Test
    public void wrongCode_canBeTypedAgain() {
        press("join");
        type("joinCode", "7KQM");
        press("enterCode");
        assertEquals(text(R.string.remote_ultra_account_bad_code), message());
        answer(true);
        assertEquals("7KQM", page.typed.get("joinCode"));

        type("joinCode", "7KQM-4XWT-9RBC-2HNP-VD5E");
        press("enterCode");
        mailbox.loop.advance(6);
        assertTrue(shows(R.string.remote_ultra_account_join_nobody));
        press("tryAgain");

        assertEquals("", page.typed.getOrDefault("joinCode", ""));
        assertTrue(page.back());
        assertFalse(page.back());
    }

    // Changing

    @Test
    public void removedDevice_givesANewCodeOnly() {
        create();
        addPhone();
        press("remove " + keyOf("phone"));
        assertTrue(shows(R.string.remote_ultra_account_remove_heading, "phone"));
        type("removeWords", words);

        press("removeNow");

        assertNull(item("wordsNext"));
        press("codeNext");
        assertEquals("", keyOf("phone"));
    }

    @Test
    public void newWords_canBeGivenUp() {
        create();
        press("words");
        type("oldWords", words);
        press("wordsNow");
        assertTrue(shows(R.string.remote_ultra_account_old_words_valid));
        press("wordsNext");
        page.sheetSaved("a", "sheet.txt");
        press("sheetBack");

        press("sheetCancel");

        assertEquals(text(R.string.remote_ultra_account_words_cancelled) + "\n\n" + text(R.string.remote_ultra_account_delete_file) + "\nsheet.txt", message());
        answer(true);
        assertFalse(page.busy());
        press("back");
        press("words");
        type("oldWords", words); // still valid
        press("wordsNow");
        assertTrue(page.hasSheet());
    }

    @Test
    public void newWordsThatCantBeSaved_areToBeDestroyed() {
        create();
        press("words");
        type("oldWords", words);
        press("wordsNow");
        laptop.full = true;

        keepSheet();
        mailbox.loop.settle();

        assertEquals(text(R.string.remote_ultra_account_not_saved) + "\n\n" + text(R.string.remote_ultra_account_new_words_lost), message());
    }

    @Test
    public void recoveredAccount_asksToRemoveTheLostDevices() {
        create();
        String code = AccountFormat.recoveryCode(AccountFormat.raw(Json.parse(laptop.read()).text("seed")));
        addHost("desk");
        laptop.erase();
        restart();

        press("recover");
        type("recoverCode", code);
        type("recoverWords", words);
        press("recoverNow");

        assertEquals("", message());
        assertTrue(shows(R.string.remote_ultra_account_recovered));
        press("words");
        assertTrue(page.back());
        assertFalse(shows(R.string.remote_ultra_account_recovered));
    }

    @Test
    public void removedComputerThatIsOff_canBeHidden() {
        create();
        FakeMailbox.Host desk = addHost("desk");
        desk.setOnline(false);
        press("remove " + desk.key());
        type("removeWords", words);
        press("removeNow");
        press("codeNext");
        assertEquals(text(R.string.remote_ultra_account_behind_removed, "desk") + " " + text(R.string.remote_ultra_account_host_off),
                item("behind " + desk.key()).text());

        press("hide " + desk.key());

        assertNull(item("behind " + desk.key()));
        assertFalse(shows(R.string.remote_ultra_account_behind_heading));
    }

    @Test
    public void changesOnTwoDevices_areComparedWithQuestions() {
        create();
        FakeMailbox.Host desk = addHost("desk"), attic = addHost("attic");
        addPhone();
        attic.setOnline(false);
        addHost("tablet");
        attic.setOnline(true);
        desk.setOnline(false);
        phone.account.remove(desk.key(), words);
        mailbox.loop.settle();
        desk.setOnline(true);
        laptop.refresh();

        assertTrue(shows(R.string.remote_ultra_account_conflict_on, "attic"));
        press("merge");
        assertTrue(shows(R.string.remote_ultra_account_merge_answer));
        type("mergeWords", words);
        press("mergeNow");
        assertEquals(text(R.string.remote_ultra_account_undecided), message());
        answer(true);
        Item question = item("keep " + desk.key());
        assertEquals(text(R.string.remote_ultra_account_question_removed, "desk"), question.text());
        assertNull(question.chosen());
        question.choose().accept(false);
        assertFalse(item("keep " + desk.key()).chosen());
        type("mergeWords", words);
        press("mergeNow");

        press("codeNext");
        assertEquals("", message());
        assertFalse(laptop.account.conflict());
        assertEquals("", keyOf("desk"));
    }

    @Test
    public void changedWordsOnTwoDevices_needBoth() {
        create();
        FakeMailbox.Host desk = addHost("desk"), attic = addHost("attic");
        addPhone();
        attic.setOnline(false);
        String before = words;
        press("words");
        type("oldWords", words);
        press("wordsNow");
        keepSheet();
        mailbox.loop.settle();
        attic.setOnline(true);
        desk.setOnline(false);
        phone.account.changeWords(before);
        mailbox.loop.settle();
        String mine = words, theirs = phone.account.sheet().words();
        phone.account.confirmWords(true);
        mailbox.loop.settle();
        desk.setOnline(true);
        laptop.refresh();
        press("merge");
        assertTrue(shows(R.string.remote_ultra_account_merge_words)); // the list could be made up
        type("mergeWords", words);
        press("mergeNow");
        assertEquals(text(R.string.remote_ultra_account_no_match) + " " + text(R.string.remote_ultra_account_no_match_sender, "attic"), message());
        answer(true);

        type("mergeWords", words);
        type("theirWords", theirs);
        press("mergeNow");
        keepSheet();
        mailbox.loop.settle();

        assertEquals("", message());
        assertFalse(laptop.account.conflict());
        assertNotEquals(mine, words); // third ones
        assertNotEquals(theirs, words);
    }

    @Test
    public void wordsThatDontFitTheListOfARemovedComputer_dontAskToRemoveIt() {
        create();
        FakeMailbox.Host desk = addHost("desk"), attic = addHost("attic");
        addPhone();
        attic.setOnline(false);
        String before = words;
        press("words");
        type("oldWords", words);
        press("wordsNow");
        keepSheet();
        mailbox.loop.settle();
        attic.setOnline(true);
        desk.setOnline(false);
        phone.account.changeWords(before);
        mailbox.loop.settle();
        phone.account.confirmWords(true);
        mailbox.loop.settle();
        press("remove " + attic.key());
        type("removeWords", words);
        press("removeNow");
        keepSheet();
        assertEquals(List.of("attic"), laptop.account.conflictWith());

        press("merge");
        type("mergeWords", words);
        press("mergeNow");

        assertEquals(text(R.string.remote_ultra_account_no_match), message());
    }

    // What comes by itself

    @Test
    public void deviceAddedElsewhere_isToldOnce() {
        create();
        addHost("desk");
        addPhone();
        phone.refresh();
        AccountPeer tablet = peer("tablet");
        phone.account.showCode();
        mailbox.loop.settle();
        tablet.account.enterCode(phone.account.join().code);
        mailbox.loop.advance(4);
        phone.account.approve(words);
        mailbox.loop.settle();

        laptop.refresh();

        assertEquals(text(R.string.remote_ultra_account_notice_device, "tablet") + "\n\n" + text(R.string.remote_ultra_account_notice_not_you), message());
        restart();
        answer(true);
        assertEquals("", message());
        restart();
        assertEquals("", message());
    }

    @Test
    public void thisDeviceRemovedElsewhere_isTold() {
        create();
        FakeMailbox.Host desk = addHost("desk");
        addPhone();
        phone.account.remove(keyOf("laptop"), words);
        mailbox.loop.settle();
        press("words");

        laptop.refresh();
        // One computer could be wrong
        assertFalse(page.back());
        assertTrue(shows(R.string.remote_ultra_account_maybe_removed, "desk"));
        desk.instead = request -> Json.of("code", "ring_ok", "list_version", 99, "list", AccountFormat.base64(desk.list),
                "signature", AccountFormat.hex(desk.signature));
        laptop.refresh();

        assertTrue(shows(R.string.remote_ultra_account_intro));
        restart(); // before the person has read it
        assertEquals(text(R.string.remote_ultra_account_removed), message());
        answer(true);
        assertEquals("", message());
        restart();
        assertEquals("", message());
    }

    @Test
    public void removedWhileTheDigitsAreCompared_leavesThePage() {
        create();
        FakeMailbox.Host desk = addHost("desk");
        addPhone();
        page = new AccountPage(laptop.account, () -> internet, () -> mailbox.loop.nowMs / 1000, this::items); // shows each change at once
        page.opened(this);
        press("add");
        AccountPeer tablet = peer("tablet");
        tablet.account.enterCode(item("code").text());
        mailbox.loop.advance(4);
        assertEquals(Kind.DIGITS, item("digits").kind());
        phone.account.remove(keyOf("laptop"), words);
        mailbox.loop.settle();
        desk.instead = request -> Json.of("code", "ring_ok", "list_version", 99, "list", AccountFormat.base64(desk.list),
                "signature", AccountFormat.hex(desk.signature));

        laptop.refresh();

        assertTrue(shows(R.string.remote_ultra_account_intro));
        assertEquals(text(R.string.remote_ultra_account_removed), message());
    }

    @Test
    public void questionThatNobodyAnswered_goesWithThePage() {
        create();
        press("leave");

        page.closed(this);

        assertEquals("", message());
    }

    @Test
    public void sheet_comesBeforeTheMessages() {
        create();
        press("words");
        type("oldWords", OTHER_WORDS);
        press("wordsNow");
        assertNotEquals("", message());
        type("oldWords", words);

        press("wordsNow");

        assertNull(page.message());
        press("sheetCancel");
        assertEquals(text(R.string.remote_ultra_account_wrong_words), message());
    }

    // Leaving

    @Test
    public void leaving_asksFirst() {
        create();
        press("leave");
        assertTrue(page.message().question());
        assertEquals(String.join("\n\n", text(R.string.remote_ultra_account_leave_question), text(R.string.remote_ultra_account_leave_access),
                text(R.string.remote_ultra_account_leave_gone)), message());

        answer(false);
        assertEquals("member", laptop.account.state());
        press("leave");
        answer(true);

        assertEquals("none", laptop.account.state());
        assertTrue(shows(R.string.remote_ultra_account_intro));
        assertEquals("", message());
    }

    @Test
    public void leavingWithAComputer_namesTheOnlyWayBack() {
        create();
        FakeMailbox.Host desk = addHost("desk");
        press("leave");
        assertTrue(message(), message().endsWith(text(R.string.remote_ultra_account_leave_only_client)));
        answer(false);

        desk.setOnline(false);
        addPhone();
        press("leave");

        assertTrue(message(), message().endsWith(text(R.string.remote_ultra_account_leave_behind)));
    }

    @Test
    public void leavingWithAHiddenNotice_warnsToo() {
        create();
        FakeMailbox.Host desk = addHost("desk");
        desk.setOnline(false);
        press("remove " + desk.key());
        type("removeWords", words);
        press("removeNow");
        keepSheet();
        laptop.account.dismiss(desk.key());
        assertTrue(laptop.account.unconfirmed().isEmpty());

        press("leave");

        assertTrue(message(), message().endsWith(text(R.string.remote_ultra_account_leave_behind)));
    }

    @Test
    public void damagedAccount_canOnlyBeLeft() throws Exception {
        laptop.write(new byte[] {'x'});
        restart();

        List<String> controls = new ArrayList<>();
        for (Item item : items()) {
            if (item.action() != null) {
                controls.add(item.id());
            }
        }

        assertEquals(List.of("leaveBroken"), controls);
        press("leaveBroken");
        answer(true);
        assertTrue(shows(R.string.remote_ultra_account_intro));
    }
}
