package com.limelight.remote_ultra;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.print.PrintManager;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.text.format.DateFormat;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;

import com.limelight.R;
import com.limelight.remote_ultra.AccountPage.Item;
import com.limelight.remote_ultra.AccountPage.Kind;
import com.limelight.utils.UiHelper;

import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Shows the {@link AccountPage}, which has all the state: Android may end this one and start another at any moment, also when the
 * phone turns. Nothing here goes into a screenshot, the recent apps, a backup or a password manager.
 */
public final class AccountActivity extends Activity {
    private static final int SAVE = 1;
    private static final int WIDEST_DP = 600;
    private static final String NEW_WORDS = "new_words"; // that some wait, and not which

    private final Object key = new Object(); // for the page, which outlives this
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable everySecond = this::refresh;
    private final Map<String, View> views = new HashMap<>(); // by the id of the item
    private AccountPage page; // null while there is no account
    private View covered, busy;
    private ScrollView scroll;
    private LinearLayout content;
    private List<Item> items;
    private String place;
    private boolean focusable; // before, a view doesn't know whether the person uses keys

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        AccountScreens screens = AccountScreens.of(this);
        if (screens == null) {
            finish();
            return;
        }
        page = screens.page;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        AccountScreens.hideOtherApps(getWindow());
        getWindow().getDecorView().setFilterTouchesWhenObscured(true); // see dispatchTouchEvent()
        UiHelper.setLocale(this);
        setTitle(R.string.remote_ultra_account_title);
        setContentView(R.layout.remote_ultra_account);
        UiHelper.notifyNewRootView(this);

        View root = findViewById(R.id.remoteUltraAccount);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            root.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO_EXCLUDE_DESCENDANTS);
        }
        root.setOnApplyWindowInsetsListener((view, insets) -> {
            int side = Math.max(0, dp(getResources().getConfiguration().screenWidthDp - WIDEST_DP) / 2);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                Insets camera = insets.getInsets(WindowInsets.Type.displayCutout());
                view.setPadding(Math.max(side, camera.left), 0, Math.max(side, camera.right),
                        insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.ime()).bottom);
            }
            else {
                view.setPadding(side, 0, side, insets.getSystemWindowInsetBottom());
            }
            return insets;
        });
        covered = findViewById(R.id.remoteUltraAccountCovered);
        busy = findViewById(R.id.remoteUltraAccountBusy);
        scroll = findViewById(R.id.remoteUltraAccountScroll);
        content = findViewById(R.id.remoteUltraAccountContent);

        page.opened(key);
        if (saved != null && saved.getBoolean(NEW_WORDS)) {
            page.newWordsLost();
        }
        refresh();
    }

    @Override
    protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putBoolean(NEW_WORDS, page != null && page.waits());
    }

    /** The phone turned. */
    @Override
    public void onConfigurationChanged(Configuration changed) {
        super.onConfigurationChanged(changed);
        if (page != null) {
            UiHelper.setLocale(this); // before Android 13 the change brings the language of the phone back
            findViewById(R.id.remoteUltraAccount).requestApplyInsets();
            refresh();
        }
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused && !focusable && page != null) {
            focusable = true;
            if (!(content.findFocus() instanceof EditText)) {
                focusFirst(); // Android took the first one, which may not be the one that the page wants
            }
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        handler.removeCallbacks(everySecond);
        leaveIfDone();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        leaveIfDone(); // from the recent apps it ends without a pause
    }

    private void leaveIfDone() {
        if (isFinishing() && page != null) {
            page.closed(key);
        }
    }

    @Override
    @SuppressWarnings("deprecation") // like the stream, see enableOnBackInvokedCallback in the manifest
    public void onBackPressed() {
        if (page == null || !page.back()) {
            super.onBackPressed();
        }
    }

    /** The window ignores touches through one of another app, and this says why. A toast could lie over a button itself. */
    @Override
    public boolean dispatchTouchEvent(MotionEvent touch) {
        boolean handled = super.dispatchTouchEvent(touch);
        if ((touch.getFlags() & MotionEvent.FLAG_WINDOW_IS_OBSCURED) != 0) {
            covered.setVisibility(View.VISIBLE);
        }
        else if (touch.getActionMasked() == MotionEvent.ACTION_UP) { // not before, as it moves what is under the finger
            covered.setVisibility(View.GONE);
        }
        return handled;
    }

    // What the page has

    /**
     * Also each time it comes to the front, see AccountScreens. Changes only what is different, so that the focus, the keyboard
     * and a screen reader stay where they are.
     */
    void refresh() {
        items = page.items(this::getString, this::save, canPrint() ? this::print : null);
        Map<String, Item> now = new HashMap<>();
        for (Item item : items) {
            now.put(item.id(), item);
        }
        for (String id : views.keySet().toArray(new String[0])) {
            if (!now.containsKey(id)) {
                content.removeView(views.remove(id));
            }
        }
        for (int i = 0; i < items.size(); i++) {
            Item item = items.get(i);
            View view = views.get(item.id());
            if (view == null) {
                view = create(item);
                views.put(item.id(), view);
                if (item.kind() == Kind.TEXT && page.place().equals(place)) {
                    content.announceForAccessibility(item.text());
                }
            }
            if (content.getChildAt(i) != view) {
                content.removeView(view);
                content.addView(view, i);
            }
            show(item, view);
        }
        boolean waited = busy.getVisibility() == View.VISIBLE;
        busy.setVisibility(page.busy() ? View.VISIBLE : View.GONE);
        content.setKeepScreenOn(page.joining()); // the other device takes a while

        if (!page.place().equals(place)) {
            arrive(place == null);
            place = page.place();
        }
        else if (waited && !page.busy() && content.findFocus() == null) {
            focusFirst(); // the controls were off until now
        }
        handler.removeCallbacks(everySecond);
        if (page.counts()) {
            handler.postDelayed(everySecond, 1000);
        }
    }

    /** Something else is on the screen. again: maybe only because the phone turned. */
    private void arrive(boolean again) {
        if (again && page.focused != null && views.containsKey(page.focused)) {
            field(views.get(page.focused)).requestFocus();
        }
        else {
            scroll.scrollTo(0, 0);
            focusFirst();
        }
        if (!again) {
            StringBuilder spoken = new StringBuilder();
            for (Item item : items) {
                if ((item.kind() != Kind.HEADING && item.kind() != Kind.TEXT) || spoken.length() > 300) {
                    break; // the words are not said aloud unless the person asks for them
                }
                spoken.append(item.text()).append('\n');
            }
            content.announceForAccessibility(spoken);
        }
    }

    /** For a remote control or a keyboard. A touch needs no focus, and would open the keyboard of the screen. */
    private void focusFirst() {
        for (Item item : items) {
            boolean button = item.kind() == Kind.MAIN_BUTTON || item.kind() == Kind.BUTTON;
            if ((button || item.isField() || item.kind() == Kind.QUESTION) && (page.first() == null || page.first().equals(item.id()))) {
                View view = views.get(item.id());
                if (!view.isInTouchMode()) {
                    (button ? view : ((ViewGroup) view).getChildAt(1)).requestFocus();
                }
                return;
            }
        }
    }

    private static EditText field(View view) {
        return (EditText) ((ViewGroup) view).getChildAt(1);
    }

    private int dp(int size) {
        return Math.round(size * getResources().getDisplayMetrics().density);
    }

    private View create(Item item) {
        View view = switch (item.kind()) {
            case HEADING -> text(22, true, false);
            case NAME -> text(18, true, false);
            case TEXT -> text(16, false, false);
            case WORD -> text(24, true, false);
            case CODE -> text(24, true, true);
            case DIGITS -> text(44, true, true);
            case FIELD, CODE_FIELD -> getLayoutInflater().inflate(R.layout.remote_ultra_account_field, content, false);
            case QUESTION -> getLayoutInflater().inflate(R.layout.remote_ultra_account_question, content, false);
            case MAIN_BUTTON -> new Button(this);
            case BUTTON -> new Button(this, null, 0, android.R.style.Widget_Material_Button_Borderless_Colored);
        };
        if (view instanceof Button button) {
            button.setAllCaps(false);
            button.setTextSize(16);
            button.setGravity(Gravity.START | Gravity.CENTER_VERTICAL); // short ones in line with the others
        }
        if (item.isField()) {
            prepare(item, view);
        }
        boolean wide = !(view instanceof Button);
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(wide ? ViewGroup.LayoutParams.MATCH_PARENT : ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        size.topMargin = dp(switch (item.kind()) {
            case HEADING, NAME -> 20;
            case BUTTON -> 0;
            default -> 8;
        });
        view.setLayoutParams(size);
        return view;
    }

    private TextView text(int size, boolean bold, boolean centered) {
        TextView text = new TextView(this);
        text.setTextSize(size);
        text.setTypeface(null, bold ? Typeface.BOLD : Typeface.NORMAL);
        text.setGravity(centered ? Gravity.CENTER_HORIZONTAL : Gravity.START);
        return text;
    }

    private void prepare(Item item, View view) {
        EditText field = field(view);
        field.setId(View.generateViewId()); // each its own, or Android gives the focus back to another one
        ((ViewGroup) view).getChildAt(0).setLabelFor(field.getId());
        // Nothing that a keyboard learns, suggests or shows in a window of its own
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD |
                (item.kind() == Kind.CODE_FIELD ? InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS : 0));
        field.setTypeface(Typeface.DEFAULT); // the one for passwords is wide, and the words don't fit
        int enter = item.action() == null ? EditorInfo.IME_ACTION_NEXT : EditorInfo.IME_ACTION_DONE;
        int noLearning = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O ? EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING : 0;
        field.setImeOptions(enter | noLearning | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN);
        field.setText(page.typed.get(item.id()));
        field.setSelection(field.length());
        field.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence text, int start, int count, int after) {}

            @Override
            public void onTextChanged(CharSequence text, int start, int before, int count) {}

            @Override
            public void afterTextChanged(Editable text) {
                page.typed.put(item.id(), text.toString());
            }
        });
        field.setOnFocusChangeListener((changed, focused) -> {
            if (focused) {
                page.focused = item.id();
            }
        });
        if (item.action() != null) {
            field.setOnEditorActionListener((edited, action, key) -> {
                if (key == null || key.getAction() == KeyEvent.ACTION_DOWN && key.getRepeatCount() == 0) {
                    item.action().run();
                }
                return key != null; // otherwise the keyboard closes
            });
        }
    }

    private void show(Item item, View view) {
        TextView text = (TextView) (view instanceof TextView ? view : ((ViewGroup) view).getChildAt(0));
        String shown = item.kind() == Kind.CODE ? item.text().replace("-", "-\u200B") : item.text(); // a new line only after a group
        if (!shown.contentEquals(text.getText())) {
            text.setText(shown);
        }
        view.setEnabled(item.enabled());
        if (item.kind() == Kind.QUESTION) {
            RadioGroup answers = view.findViewById(R.id.remoteUltraAccountAnswers);
            answers.setOnCheckedChangeListener(null);
            answers.check(item.chosen() == null ? View.NO_ID : item.chosen() ? R.id.remoteUltraAccountYes : R.id.remoteUltraAccountNo);
            answers.setOnCheckedChangeListener((group, id) -> item.choose().accept(id == R.id.remoteUltraAccountYes));
            for (int i = 0; i < answers.getChildCount(); i++) {
                RadioButton answer = (RadioButton) answers.getChildAt(i);
                answer.setEnabled(item.enabled());
                answer.setContentDescription(answer.getText() + ", " + item.spoken());
            }
        }
        else if (item.isField()) {
            EditText field = field(view);
            field.setEnabled(item.enabled());
            String typed = page.typed.getOrDefault(item.id(), "");
            if (!typed.contentEquals(field.getText())) {
                field.setText(typed); // the page took it away
            }
        }
        else {
            text.setContentDescription(item.spoken());
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                text.setAccessibilityHeading(item.kind() == Kind.HEADING);
            }
            if (item.action() != null) {
                text.setOnClickListener(clicked -> item.action().run());
            }
        }
    }

    // The recovery sheet on paper or in a file

    private String sheetText() {
        return page.sheetText(this::getString, getString(R.string.app_label), DateFormat.getLongDateFormat(this).format(new Date()));
    }

    private boolean canPrint() {
        return getSystemService(PRINT_SERVICE) != null &&
                (Build.VERSION.SDK_INT < Build.VERSION_CODES.N || getPackageManager().hasSystemFeature(PackageManager.FEATURE_PRINTING));
    }

    private void print() {
        String name = getString(R.string.remote_ultra_account_your_recovery_code);
        ((PrintManager) getSystemService(PRINT_SERVICE)).print(name, new SheetPrinter(this, name, sheetText()), null);
    }

    private void save() {
        // By itself it doesn't offer a cloud, where the code would stay
        Intent ask = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("text/plain").putExtra(Intent.EXTRA_LOCAL_ONLY, true)
                .putExtra(Intent.EXTRA_TITLE, getString(R.string.app_label).toLowerCase(Locale.ROOT).replace(' ', '-') + "-recovery-" +
                        new SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(new Date()) + ".txt");
        try {
            startActivityForResult(ask, SAVE);
        } catch (ActivityNotFoundException e) { // some televisions
            page.sheetNotSaved(null);
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        if (request != SAVE || result != RESULT_OK || data == null || data.getData() == null || !page.hasSheet()) {
            return;
        }
        Uri file = data.getData();
        boolean emptied = false; // until then it may be an older file of the person, still whole
        try (OutputStream to = getContentResolver().openOutputStream(file, "wt")) {
            emptied = to != null;
            to.write(sheetText().getBytes(StandardCharsets.UTF_8));
        } catch (IOException | RuntimeException e) { // whatever the program behind that folder throws
            String lost = null;
            if (emptied) {
                lost = nameOf(file);
                delete(file);
            }
            page.sheetNotSaved(lost);
            return;
        }
        page.sheetSaved(nameOf(file));
    }

    private void delete(Uri file) {
        try {
            DocumentsContract.deleteDocument(getContentResolver(), file);
        } catch (IOException | RuntimeException e) {
            // not every folder can, and the page says that nothing was saved
        }
    }

    private String nameOf(Uri file) {
        try (Cursor row = getContentResolver().query(file, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (row != null && row.moveToFirst() && row.getString(0) != null) {
                return row.getString(0);
            }
        } catch (RuntimeException e) {
            // the file is there, and its address will do
        }
        return file.getLastPathSegment();
    }
}
