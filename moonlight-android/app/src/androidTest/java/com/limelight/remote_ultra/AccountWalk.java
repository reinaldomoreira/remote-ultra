package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Instrumentation;
import android.app.UiAutomation;
import android.content.ComponentName;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.graphics.drawable.AnimationDrawable;
import android.graphics.drawable.ColorDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.preference.PreferenceManager;
import android.util.Base64;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.ProgressBar;
import android.widget.TextView;

import com.limelight.BuildConfig;
import com.limelight.PcView;
import com.limelight.R;
import com.limelight.preferences.StreamSettings;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.function.BiFunction;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;

/**
 * Walks through the screens of the account on an emulated phone, as a person with a screen reader would: it finds everything by
 * the texts that Android gives to one. The other devices and the mailbox are in this process, and their time passes when this
 * says so.
 *   adb shell am instrument -w [-e language pt-BR] [-e pictures <prefix>] <id>.debug.test/com.limelight.remote_ultra.AccountWalk
 * Ends with INSTRUMENTATION_CODE: -1 if all is well. The pictures are in files/pictures of the app.
 */
public final class AccountWalk extends Instrumentation {
    private static final long DEADLINE_MS = 20_000;
    private static final String OTHER_WORDS = "river candy oxygen salute jungle";

    private final FakeMailbox mailbox = new FakeMailbox();
    private Json lists;
    private AccountPeer mine, phone;
    private FakeMailbox.Host desk; // the newest one
    private String language, pictures, words;
    private int picture;
    private volatile Activity shown;
    private volatile boolean turnsPaused;
    private final AnimationDrawable spinner = new AnimationDrawable(); // unlike Android's own it says at once that it stopped

    @Override
    public void onCreate(Bundle arguments) {
        super.onCreate(arguments);
        language = arguments.getString("language", "en");
        pictures = arguments.getString("pictures");
        start();
    }

    @Override
    public void onStart() {
        Bundle result = new Bundle();
        try {
            walk();
            finish(Activity.RESULT_OK, result);
        } catch (Throwable e) {
            result.putString("failed", Log.getStackTraceString(e));
            try {
                result.putString("screen", screen());
                shoot("failed");
            } catch (Throwable again) {
                // the first one tells
            }
            finish(Activity.RESULT_CANCELED, result);
        }
    }

    @Override
    public void callActivityOnResume(Activity activity) {
        super.callActivityOnResume(activity);
        shown = activity;
    }

    @Override
    public void callActivityOnPause(Activity activity) {
        super.callActivityOnPause(activity);
        turnsPaused |= activity instanceof PcView && spinner.isRunning();
    }

    private void walk() throws Exception {
        PreferenceManager.getDefaultSharedPreferences(getTargetContext()).edit().putString("list_languages", language).commit();
        getUiAutomation().setRotation(UiAutomation.ROTATION_FREEZE_0);
        offered();

        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (InputStream vectors = getContext().getAssets().open("list.json")) {
            byte[] part = new byte[65536];
            for (int read; (read = vectors.read(part)) > 0; ) {
                bytes.write(part, 0, read);
            }
        }
        lists = Json.parse(bytes.toByteArray());
        invitation();
        runOnMainSync(() -> {
            mine = peer("laptop");
            phone = peer("phone");
        });
        useAccount();

        create();
        addDevices();
        change();
        recover();
        join();
        notices();
    }

    // The steps

    /** The app with its own account, which contacts nobody before the person creates or joins one. */
    private void offered() {
        open(PcView.class);
        await("the list of computers", () -> shown.findViewById(R.id.no_pc_found_layout) != null &&
                language.startsWith(shown.getResources().getConfiguration().locale.getLanguage()));
        node(text(R.string.searching_pc));
        node(text(R.string.remote_ultra_account_line_none));
        runOnMainSync(() -> {
            spinner.addFrame(new ColorDrawable(), 100);
            spinner.addFrame(new ColorDrawable(), 100);
            ((ProgressBar) shown.findViewById(R.id.pcs_loading)).setIndeterminateDrawable(spinner);
        });
        await("a spinner that turns", spinner::isRunning);
        open(StreamSettings.class);
        node(text(R.string.remote_ultra_account_open));
        runOnMainSync(shown::finish);
        await("the list of computers", () -> shown instanceof PcView);
        assertFalse("the spinner turns below another screen", turnsPaused); // on Android 11 that froze the app
        await("the spinner turns again", spinner::isRunning);
    }

    /** A link that another app opens, up to the approval. The app without an address for such links hides all of this. */
    private void invitation() throws Exception {
        Activity list = shown;
        Uri link = Uri.parse(BuildConfig.INVITE_SCHEME + ":invite/");
        Intent opens = new Intent(Intent.ACTION_VIEW, link).addCategory(Intent.CATEGORY_BROWSABLE).setPackage(getTargetContext().getPackageName())
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        PackageManager packages = getTargetContext().getPackageManager();
        ComponentName screen = new ComponentName(getTargetContext(), InviteActivity.class);
        if (InviteActivity.invites == null) {
            assertNull(packages.resolveActivity(opens, 0));
        }
        InvitePeer computer = new InvitePeer(mailbox, AccountPeer.certificateOf(lists, "desk"));
        ArrayList<Consumer<String>> added = new ArrayList<>();
        BiFunction<Context, byte[], Invite> before = InviteActivity.invites;
        packages.setComponentEnabledSetting(screen, PackageManager.COMPONENT_ENABLED_STATE_ENABLED, PackageManager.DONT_KILL_APP);
        try {
            runOnMainSync(() -> InviteActivity.invites = (context, code) -> new Invite(code, new Invite.Config(mailbox,
                    () -> AccountFormat.readBase64(AccountPeer.certificateOf(lists, "phone"), AccountFormat.MAX_CERTIFICATE), "phone", () -> true,
                    (certificate, name, addresses, result) -> added.add(result), () -> mailbox.loop.nowMs / 1000, mailbox.loop)));
            getTargetContext().startActivity(opens);
            await("the invitation", () -> shown instanceof InviteActivity && shown.hasWindowFocus());
            node(text(R.string.remote_ultra_invite_bad_code));
            assertUncovered(shown.getWindow(), true);

            // Another link takes the place of one that asks nothing
            getTargetContext().startActivity(opens.setData(Uri.parse(link + Base64.encodeToString(computer.code, Base64.URL_SAFE | Base64.NO_WRAP))));
            node(text(R.string.remote_ultra_invite_warning, "phone"));
            shoot("invitation");
            settle();
            assertTrue(computer.received.isEmpty());
            click(R.string.remote_ultra_invite_ask);
            settle();
            node(text(R.string.remote_ultra_invite_number));
            String number = AccountPage.spelled(computer.number);
            node(number);
            shoot("invitation-number");
            getTargetContext().startActivity(opens.setData(link)); // it must not end the request
            turn(true);
            node(number);
            shoot("invitation-turned");
            turn(false);
            onMain(() -> computer.decided = "approved", 5);
            node(text(R.string.remote_ultra_invite_adding, "desk"));
            runOnMainSync(() -> added.get(0).accept("unreachable"));
            node(text(R.string.remote_ultra_invite_unreachable, "desk") + "\n\n" + text(R.string.remote_ultra_invite_network_cgnat));
            shoot("invitation-unreachable");
            click(R.string.remote_ultra_invite_computers);
            await("the list of computers", () -> shown == list && list.hasWindowFocus());
        } finally {
            runOnMainSync(() -> InviteActivity.invites = before);
            packages.setComponentEnabledSetting(screen, PackageManager.COMPONENT_ENABLED_STATE_DEFAULT, PackageManager.DONT_KILL_APP);
        }
    }

    private void create() throws Exception {
        Rect line = new Rect();
        AccessibilityNodeInfo button = node(text(R.string.remote_ultra_account_line_none));
        button.getBoundsInScreen(line);
        shoot("list");
        Activity list = shown;
        if (button.isVisibleToUser()) { // with the largest letters on a small phone it isn't
            for (int action : new int[] {MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP}) { // with a finger
                sendPointerSync(MotionEvent.obtain(SystemClock.uptimeMillis(), SystemClock.uptimeMillis(), action, line.centerX(), line.centerY(), 0));
            }
        }
        else {
            click(R.string.remote_ultra_account_line_none);
        }
        node(text(R.string.remote_ultra_account_intro));
        press(KeyEvent.KEYCODE_BACK);
        await("the list of computers", () -> shown == list && list.hasWindowFocus());
        open(StreamSettings.class);
        node(text(R.string.remote_ultra_account_summary));
        shoot("settings");
        click(R.string.remote_ultra_account_open);
        node(text(R.string.remote_ultra_account_intro));
        shoot("intro");

        click(R.string.remote_ultra_account_create);
        node(text(R.string.remote_ultra_account_one_moment));
        shoot("busy");
        settle();
        node(text(R.string.remote_ultra_account_write_words));

        // Android ends the app before the person wrote them down
        String code = mine.account.unsavedCode();
        runOnMainSync(mine::restart);
        useAccount();
        node(text(R.string.remote_ultra_account_sheet_again_alone));
        node(AccountPage.spelled(code));
        shoot("sheet-again");
        click(R.string.remote_ultra_account_start_again);
        settle();
        node(text(R.string.remote_ultra_account_write_words));
        assertNotEquals(code, mine.account.unsavedCode());

        words = mine.account.sheet().words();
        String[] each = words.split(" ");
        for (int i = 0; i < 5; i++) {
            node(i + 1 + ".  " + each[i]);
        }
        shoot("words");
        turn(true);
        node("1.  " + each[0]);
        shoot("words-turned");
        turn(false);
        press(KeyEvent.KEYCODE_BACK); // the only copy of the words doesn't go away
        node("1.  " + each[0]);
        String next = text(R.string.remote_ultra_account_wrote_them_down);
        touch(next, MotionEvent.FLAG_WINDOW_IS_OBSCURED);
        node(text(R.string.remote_ultra_account_covered));
        node(next);
        shoot("covered");
        touch(next, 0);
        node(text(R.string.remote_ultra_account_code_use));
        await("no word about another app", () -> find(text(R.string.remote_ultra_account_covered)) == null);
        save(mine.account.unsavedCode());
        shoot("code");
        click(R.string.remote_ultra_account_have_code);

        int[] asked = new int[2];
        for (int i = 0, found = 0; i < 5; i++) {
            if (find(text(R.string.remote_ultra_account_word, i + 1)) != null) {
                asked[found++] = i;
            }
        }
        type(text(R.string.remote_ultra_account_word, asked[0] + 1), each[asked[0]]);
        turn(true); // in the middle
        type(text(R.string.remote_ultra_account_word, asked[1] + 1), "x");
        click(R.string.remote_ultra_account_finish);
        node(text(R.string.remote_ultra_account_check_wrong));
        turn(false);
        shoot("check");
        type(text(R.string.remote_ultra_account_word, asked[1] + 1), each[asked[1]]);
        click(R.string.remote_ultra_account_finish);
        node(text(R.string.remote_ultra_account_first_computer));
        assertEquals("", mine.account.unsavedCode());
        shoot("no-computer");
    }

    /** Android's own window for files is another program: this answers in its place. */
    private void save(String code) throws Exception {
        Uri disk = Uri.parse("content://com.limelight.remote_ultra.full");
        pick(Uri.withAppendedPath(disk, "locked.txt"));
        node(text(R.string.remote_ultra_account_file_not_saved));
        assertFalse(deletedOn(disk));
        String saved = text(R.string.remote_ultra_account_saved) + " sheet.txt";
        pick(Uri.withAppendedPath(disk, "sheet.txt"));
        node(saved);
        pick(Uri.withAppendedPath(disk, "sheet.txt"));
        await("the file without the sheet is deleted", () -> deletedOn(disk));
        await("it is not called saved", () -> find(saved) == null);

        File file = new File(getTargetContext().getCacheDir(), "sheet.txt");
        pick(Uri.fromFile(file));
        node(saved);
        String written = new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8);
        assertTrue(written, written.contains("\n" + code + "\n"));
        assertTrue(file.delete());
    }

    private void pick(Uri file) throws Exception {
        IntentFilter asks = new IntentFilter(Intent.ACTION_CREATE_DOCUMENT, "text/plain");
        asks.addCategory(Intent.CATEGORY_OPENABLE);
        ActivityMonitor picker = addMonitor(asks, new ActivityResult(Activity.RESULT_OK, new Intent().setData(file)), true);
        click(R.string.remote_ultra_account_save_file);
        await("the window for files", () -> picker.getHits() == 1);
        removeMonitor(picker);
    }

    private boolean deletedOn(Uri disk) {
        return getTargetContext().getContentResolver().call(disk, "", null, null).getBoolean("deleted");
    }

    /** A folder where a file can be written only once, and locked.txt not at all. In the process of the test app. */
    public static final class FullDisk extends ContentProvider {
        private boolean deleted;

        private File file() {
            return new File(getContext().getCacheDir(), "sheet.txt");
        }

        @Override
        public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
            if (uri.getLastPathSegment().equals("locked.txt")) {
                deleted = false; // the walk starts with it
                file().delete();
                throw new FileNotFoundException();
            }
            return ParcelFileDescriptor.open(file(), file().exists() ? ParcelFileDescriptor.MODE_READ_ONLY
                    : ParcelFileDescriptor.MODE_CREATE | ParcelFileDescriptor.MODE_WRITE_ONLY);
        }

        @Override
        public Bundle call(String method, String argument, Bundle extras) {
            if (method.equals("android:deleteDocument")) {
                deleted = true; // or asked to be
                file().delete();
            }
            Bundle state = new Bundle();
            state.putBoolean("deleted", deleted);
            return state;
        }

        @Override
        public boolean onCreate() {
            return true;
        }

        @Override
        public String getType(Uri uri) {
            return "text/plain";
        }

        @Override
        public Cursor query(Uri uri, String[] columns, String selection, String[] values, String order) {
            return null;
        }

        @Override
        public Uri insert(Uri uri, ContentValues values) {
            return null;
        }

        @Override
        public int update(Uri uri, ContentValues values, String selection, String[] arguments) {
            return 0;
        }

        @Override
        public int delete(Uri uri, String selection, String[] arguments) {
            return 0;
        }
    }

    private void addDevices() throws Exception {
        click(R.string.remote_ultra_account_add);
        settle();
        String code = mine.account.join().code;
        node(AccountPage.spelled(code));
        shoot("code-for-device");
        turn(true);
        node(AccountPage.spelled(code));
        turn(false);
        onMain(() -> phone.account.enterCode(code), 4);
        node(text(R.string.remote_ultra_account_device_wants, "phone"));
        assertEquals(phone.account.join().digits, mine.account.join().digits);
        type(text(R.string.remote_ultra_account_five_words), words);
        turn(true); // in the middle
        assertEquals(words, String.valueOf(field(text(R.string.remote_ultra_account_five_words)).getText()));
        turn(false);
        shoot("compare");
        onMain(() -> phone.account.confirmDigits(), 0);
        click(R.string.remote_ultra_account_same_add);
        settle();
        node(text(R.string.remote_ultra_account_device_added, "phone"));
        runOnMainSync(() -> mailbox.loop.advance(4));
        assertEquals("member", phone.account.state());
        click(R.string.remote_ultra_account_done);

        click(R.string.remote_ultra_account_add);
        settle();
        AccountPeer.HostJoin[] host = new AccountPeer.HostJoin[1];
        runOnMainSync(() -> host[0] = new AccountPeer.HostJoin(mailbox, computer(), mine.account.join().code));
        node(text(R.string.remote_ultra_account_computer_wants, "desk"));
        type(text(R.string.remote_ultra_account_five_words), words);
        click(R.string.remote_ultra_account_same_add);
        settle();
        node(text(R.string.remote_ultra_account_being_added, "desk"));
        onMain(() -> host[0].complete(), 10);
        node(text(R.string.remote_ultra_account_computer_added, "desk"));
        click(R.string.remote_ultra_account_done);
        node(text(R.string.remote_ultra_account_device_up_to_date));
        shoot("devices");
    }

    private void change() throws Exception {
        click(text(R.string.remote_ultra_account_remove) + " phone");
        node(text(R.string.remote_ultra_account_remove_heading, "phone"));
        type(text(R.string.remote_ultra_account_five_words), OTHER_WORDS);
        shoot("remove");
        click(R.string.remote_ultra_account_remove);
        settle();
        node(text(R.string.remote_ultra_account_wrong_words));
        shoot("message");
        turn(true);
        node(text(R.string.remote_ultra_account_wrong_words)); // it comes back
        turn(false);
        click(android.R.string.ok);
        type(text(R.string.remote_ultra_account_five_words), words);
        click(R.string.remote_ultra_account_remove);
        settle();
        node(text(R.string.remote_ultra_account_code_replaces));
        click(R.string.remote_ultra_account_have_code);
        node(text(R.string.remote_ultra_account_device_up_to_date));
        assertNull(find("phone"));

        click(R.string.remote_ultra_account_new_words);
        type(text(R.string.remote_ultra_account_words_now), words);
        shoot("new-words");
        click(R.string.remote_ultra_account_continue);
        settle();
        node(text(R.string.remote_ultra_account_old_words_valid));
        click(R.string.remote_ultra_account_cancel);
        settle();
        node(text(R.string.remote_ultra_account_words_cancelled));
        click(android.R.string.ok);
        press(KeyEvent.KEYCODE_BACK);
        node(text(R.string.remote_ultra_account_devices));
    }

    private void recover() throws Exception {
        String code = AccountFormat.recoveryCode(AccountFormat.raw(Json.parse(mine.read()).text("seed")));
        click(R.string.remote_ultra_account_leave);
        node(leaveQuestion());
        assertUncovered(AccountScreens.instance.dialog.getWindow(), true);
        shoot("leave");
        turn(true);
        node(leaveQuestion());
        turn(false);
        click(R.string.yes);
        node(text(R.string.remote_ultra_account_intro));

        runOnMainSync(() -> desk.setOnline(true)); // now at the topic of the newest recovery code
        click(R.string.remote_ultra_account_lost_devices);
        type(text(R.string.remote_ultra_account_recovery_code), code);
        turn(true);
        type(text(R.string.remote_ultra_account_five_words), words);
        turn(false);
        assertEquals(code, String.valueOf(field(text(R.string.remote_ultra_account_recovery_code)).getText()));
        shoot("recover");
        click(R.string.remote_ultra_account_recover_now);
        settle();
        node(text(R.string.remote_ultra_account_recovered));
        shoot("recovered");
        click(R.string.remote_ultra_account_leave);
        click(R.string.yes);
        node(text(R.string.remote_ultra_account_intro));
    }

    private String leaveQuestion() {
        return String.join("\n\n", text(R.string.remote_ultra_account_leave_question), text(R.string.remote_ultra_account_leave_access),
                text(R.string.remote_ultra_account_leave_only_client));
    }

    /** With the keys of a remote control. */
    private void join() throws Exception {
        runOnMainSync(phone.account::leave);
        onMain(phone.account::create, 0);
        words = phone.account.sheet().words();
        runOnMainSync(() -> {
            phone.account.confirmSheet();
            phone.account.showCode();
            mailbox.loop.settle();
            AccountPeer.HostJoin host = new AccountPeer.HostJoin(mailbox, computer(), phone.account.join().code);
            phone.account.approve(words);
            mailbox.loop.settle();
            host.complete();
            phone.account.showCode();
            mailbox.loop.settle();
        });

        setInTouchMode(false);
        click(R.string.remote_ultra_account_join);
        type(text(R.string.remote_ultra_account_code_hint, "7KQM-4XWT-9RBC-2HNP-VD5E"), phone.account.join().code);
        shoot("enter-code");
        click(R.string.remote_ultra_account_continue);
        node(text(R.string.remote_ultra_account_looking));
        runOnMainSync(() -> mailbox.loop.advance(4));
        node(text(R.string.remote_ultra_account_same_digits));
        assertFocus(R.string.remote_ultra_account_cancel);
        turn(true);
        node(text(R.string.remote_ultra_account_same_digits));
        assertFocus(R.string.remote_ultra_account_cancel);
        turn(false);
        shoot("digits");
        press(KeyEvent.KEYCODE_DPAD_UP);
        assertFocus(R.string.remote_ultra_account_same);
        press(KeyEvent.KEYCODE_DPAD_CENTER);
        node(text(R.string.remote_ultra_account_type_on_other));
        onMain(() -> phone.account.approve(words), 4);
        node(text(R.string.remote_ultra_account_joined));
        assertFocus(R.string.remote_ultra_account_done);
        press(KeyEvent.KEYCODE_DPAD_CENTER);
        node(text(R.string.remote_ultra_account_devices));
    }

    private void notices() throws Exception {
        runOnMainSync(shown::finish);
        await("the settings", () -> shown instanceof StreamSettings);
        boolean[] early = new boolean[1];
        runOnMainSync(() -> { // on the other device
            AccountPeer tablet = peer("tablet");
            phone.account.showCode();
            mailbox.loop.settle();
            tablet.account.enterCode(phone.account.join().code);
            mailbox.loop.advance(4);
            phone.account.approve(words);
            mailbox.loop.settle();
            mine.refresh();
            early[0] = AccountScreens.instance.dialog.getButton(AlertDialog.BUTTON_POSITIVE).isEnabled();
        });
        assertFalse(early[0]);
        assertUncovered(AccountScreens.instance.dialog.getWindow(), false);
        String notice = text(R.string.remote_ultra_account_notice_device, "tablet") + "\n\n" + text(R.string.remote_ultra_account_notice_not_you);
        node(notice);
        await("the focus on the text, and not on the button", () -> {
            AccessibilityNodeInfo focused = getUiAutomation().findFocus(AccessibilityNodeInfo.FOCUS_INPUT);
            return focused != null && notice.contentEquals(String.valueOf(focused.getText()));
        });
        shoot("notice");
        runOnMainSync(shown::finish);
        await("the list of computers", () -> shown instanceof PcView);
        node(notice); // on any screen, until it is read
        click(android.R.string.ok);
        await("no notice", () -> mine.account.notices().isEmpty());
        assertFalse(shown.isFinishing());
    }

    // What the steps are made of

    private AccountPeer peer(String name) {
        return new AccountPeer(mailbox, name, AccountPeer.certificateOf(lists, name), () -> true);
    }

    private FakeMailbox.Host computer() {
        return desk = mailbox.new Host("desk", AccountPeer.certificateOf(lists, "desk"));
    }

    /** As after a start of the app, on the screen that is there. */
    private void useAccount() {
        Activity before = shown;
        runOnMainSync(() -> {
            if (AccountScreens.instance != null) {
                before.getApplication().unregisterActivityLifecycleCallbacks(AccountScreens.instance);
                AccountScreens.instance.shown = before; // the screens below still know it, and it must do nothing more
                AccountScreens.instance = null;
            }
            try {
                Field account = AccountHosts.class.getDeclaredField("account");
                account.setAccessible(true);
                account.set(null, mine.account);
                Field loop = AccountHosts.class.getDeclaredField("loop"); // the list of computers would make it act by itself
                loop.setAccessible(true);
                loop.set(null, null);
            } catch (ReflectiveOperationException e) {
                throw new AssertionError(e);
            }
            before.recreate();
        });
        await("the new activity", () -> shown != before);
    }

    /** What the main thread has to do by now. waitForIdleSync() would wait for as long as something on the screen turns. */
    private void drain() {
        runOnMainSync(() -> {});
    }

    private void onMain(Runnable work, int seconds) {
        runOnMainSync(() -> {
            work.run();
            mailbox.loop.advance(seconds);
        });
    }

    /** What the account does in the background. */
    private void settle() {
        drain();
        runOnMainSync(mailbox.loop::settle);
    }

    private void open(Class<? extends Activity> activity) {
        getTargetContext().startActivity(new Intent(getTargetContext(), activity).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        await(activity.getSimpleName(), () -> activity.isInstance(shown) && shown.hasWindowFocus());
    }

    private void turn(boolean landscape) {
        Activity before = shown;
        int orientation = before.getResources().getConfiguration().orientation;
        getUiAutomation().setRotation(landscape ? UiAutomation.ROTATION_FREEZE_90 : UiAutomation.ROTATION_FREEZE_0);
        String title = text(R.string.remote_ultra_account_title);
        await("the turn", () -> before.getResources().getConfiguration().orientation != orientation);
        runOnMainSync(before::recreate); // as Android does for other changes
        await("another activity", () -> shown != before);
        drain();
        assertEquals(title, text(R.string.remote_ultra_account_title)); // the language stays
    }

    private String text(int id, Object... values) {
        return shown.getString(id, values);
    }

    private static void await(String what, BooleanSupplier done) {
        long end = SystemClock.uptimeMillis() + DEADLINE_MS;
        while (!done.getAsBoolean()) {
            assertTrue("never came: " + what, SystemClock.uptimeMillis() < end);
            SystemClock.sleep(50);
        }
    }

    /** Null if nothing in the window in front has this text now. */
    private AccessibilityNodeInfo find(String text) {
        AccessibilityNodeInfo window = getUiAutomation().getRootInActiveWindow();
        return window == null ? null : find(window, text);
    }

    private static AccessibilityNodeInfo find(AccessibilityNodeInfo node, String text) {
        CharSequence said = node.getContentDescription() != null ? node.getContentDescription() : node.getText();
        if (said != null && text.equalsIgnoreCase(said.toString()) && !node.isEditable()) {
            return node;
        }
        for (int i = 0; i < node.getChildCount(); i++) {
            AccessibilityNodeInfo child = node.getChild(i), found = child == null ? null : find(child, text);
            if (found != null) {
                return found;
            }
        }
        return null;
    }

    /** For the log of a failure. The two lists differ if Android gave a screen reader something old, or a window lies in front. */
    private String screen() {
        StringBuilder all = new StringBuilder();
        runOnMainSync(() -> {
            View focused = shown.getCurrentFocus();
            all.append(shown.getClass().getSimpleName()).append(shown.hasWindowFocus() ? ", in front" : ", not in front").append(", focus on ")
                    .append(focused instanceof TextView ? "\"" + ((TextView) focused).getText() + "\"" : focused).append("\nviews:");
            addTexts(shown.getWindow().getDecorView(), all);
        });
        all.append("\nfor a screen reader:");
        addTexts(getUiAutomation().getRootInActiveWindow(), all);
        return all.toString();
    }

    private static void addTexts(View view, StringBuilder all) {
        if (view instanceof TextView && view.isShown()) {
            all.append("\n  ").append(((TextView) view).getText());
        }
        for (int i = 0; view instanceof ViewGroup && i < ((ViewGroup) view).getChildCount(); i++) {
            addTexts(((ViewGroup) view).getChildAt(i), all);
        }
    }

    private static void addTexts(AccessibilityNodeInfo node, StringBuilder all) {
        if (node == null) {
            return;
        }
        if (node.getText() != null) {
            all.append("\n  ").append(node.getText());
        }
        for (int i = 0; i < node.getChildCount(); i++) {
            addTexts(node.getChild(i), all);
        }
    }

    private AccessibilityNodeInfo node(String text) {
        AccessibilityNodeInfo[] found = new AccessibilityNodeInfo[1];
        await("\"" + text + "\"", () -> (found[0] = find(text)) != null);
        return found[0];
    }

    private void click(int text) {
        click(text(text));
    }

    private void click(String text) {
        await("a button with \"" + text + "\"", () -> {
            AccessibilityNodeInfo node = findButton(getUiAutomation().getRootInActiveWindow(), text);
            return node != null && node.performAction(AccessibilityNodeInfo.ACTION_CLICK);
        });
        drain();
    }

    /** With a heading of the same text the button is meant. */
    private static AccessibilityNodeInfo findButton(AccessibilityNodeInfo node, String text) {
        if (node == null) {
            return null;
        }
        AccessibilityNodeInfo found = find(node, text);
        if (found == null) {
            return null;
        }
        for (AccessibilityNodeInfo at = found; at != null; at = at.getParent()) {
            if (at.isClickable() && at.isEnabled()) {
                return at; // a row of the settings is, and not its title
            }
        }
        for (int i = 0; i < node.getChildCount(); i++) {
            found = findButton(node.getChild(i), text);
            if (found != null) {
                return found;
            }
        }
        return null;
    }

    /** The field under a label, which a screen reader reads for it. */
    private AccessibilityNodeInfo field(String label) {
        AccessibilityNodeInfo[] found = new AccessibilityNodeInfo[1];
        await("a field for \"" + label + "\"", () -> (found[0] = editable(getUiAutomation().getRootInActiveWindow(), label)) != null);
        return found[0];
    }

    private static AccessibilityNodeInfo editable(AccessibilityNodeInfo node, String label) {
        if (node == null) {
            return null;
        }
        if (node.isEditable() && node.getLabeledBy() != null && label.contentEquals(String.valueOf(node.getLabeledBy().getText()))) {
            return node;
        }
        for (int i = 0; i < node.getChildCount(); i++) {
            AccessibilityNodeInfo found = editable(node.getChild(i), label);
            if (found != null) {
                return found;
            }
        }
        return null;
    }

    /** Not to a dialog that is closing, nor to a window that is still turning, which loses the focus once more: this waits for both. */
    private void press(int key) {
        await("the focus of the window", () -> shown.hasWindowFocus());
        long now = SystemClock.uptimeMillis();
        for (int action : new int[] {KeyEvent.ACTION_DOWN, KeyEvent.ACTION_UP}) {
            assertTrue(getUiAutomation().injectInputEvent(new KeyEvent(now, now, action, key, 0, 0, KeyCharacterMap.VIRTUAL_KEYBOARD, 0,
                    KeyEvent.FLAG_FROM_SYSTEM, InputDevice.SOURCE_KEYBOARD), true));
        }
    }

    private void type(String label, String text) {
        Bundle value = new Bundle();
        value.putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, text);
        assertTrue(field(label).performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, value));
        drain();
    }

    private void assertFocus(int text) {
        String expected = text(text);
        await("the focus on \"" + expected + "\"", () -> {
            View focused = shown.getCurrentFocus();
            return focused instanceof TextView && expected.contentEquals(((TextView) focused).getText());
        });
    }

    /** filters: also ignores touches through a window of another app. */
    private static void assertUncovered(Window window, boolean filters) {
        assertEquals(filters, window.getDecorView().getFilterTouchesWhenObscured());
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            assertTrue(window.getAttributes().toString().contains("HIDE_NON_SYSTEM_OVERLAY_WINDOWS"));
        }
    }

    /** With a finger, on the middle of a button. flags: as Android gives them with the touch. */
    private void touch(String button, int flags) {
        runOnMainSync(() -> {
            ArrayList<View> found = new ArrayList<>();
            View window = shown.getWindow().getDecorView();
            window.findViewsWithText(found, button, View.FIND_VIEWS_WITH_TEXT);
            View view = found.get(0);
            view.requestRectangleOnScreen(new Rect(0, 0, view.getWidth(), view.getHeight()), true);
            int[] place = new int[2];
            view.getLocationInWindow(place);
            MotionEvent.PointerProperties finger = new MotionEvent.PointerProperties();
            finger.id = 0; // by default it is invalid, and Android 15 ends the app
            finger.toolType = MotionEvent.TOOL_TYPE_FINGER;
            MotionEvent.PointerCoords at = new MotionEvent.PointerCoords();
            at.x = place[0] + view.getWidth() / 2f;
            at.y = place[1] + view.getHeight() / 2f;
            long now = SystemClock.uptimeMillis();
            for (int action : new int[] {MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP}) {
                window.dispatchTouchEvent(MotionEvent.obtain(now, now, action, 1, new MotionEvent.PointerProperties[] {finger},
                        new MotionEvent.PointerCoords[] {at}, 0, 0, 1, 1, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, flags));
            }
        });
        drain();
    }

    /** First it checks that nobody else can take a picture of a screen of the account, or lie over it. */
    private void shoot(String name) throws Exception {
        drain();
        boolean secret = shown instanceof AccountActivity;
        assertEquals(secret, (shown.getWindow().getAttributes().flags & WindowManager.LayoutParams.FLAG_SECURE) != 0);
        if (secret) {
            assertUncovered(shown.getWindow(), true);
        }
        if (pictures == null) {
            return;
        }
        if (secret) {
            runOnMainSync(() -> shown.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_SECURE));
        }
        getUiAutomation().waitForIdle(500, DEADLINE_MS);
        Bitmap screen = getUiAutomation().takeScreenshot();
        assertNotNull(name, screen);
        File folder = new File(getTargetContext().getFilesDir(), "pictures");
        assertTrue(folder.isDirectory() || folder.mkdirs());
        try (FileOutputStream file = new FileOutputStream(new File(folder, String.format("%s-%02d-%s.png", pictures, ++picture, name)))) {
            screen.compress(Bitmap.CompressFormat.PNG, 100, file);
        }
        if (secret) {
            runOnMainSync(() -> shown.getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE));
        }
    }
}
