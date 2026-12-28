package com.limelight.remote_ultra;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Application;
import android.content.Context;
import android.content.Intent;
import android.graphics.Insets;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.preference.Preference;
import android.preference.PreferenceCategory;
import android.preference.PreferenceScreen;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.RelativeLayout;

import com.limelight.Game;
import com.limelight.R;
import com.limelight.ShortcutTrampoline;

/** Where the account shows up in the app: its entry in the settings, a line in the empty list of computers, and what it has to say on any screen. */
public final class AccountScreens implements Application.ActivityLifecycleCallbacks {
    private static final int WIDEST_DP = 600;

    static AccountScreens instance; // main thread; null until there is an account

    final AccountPage page;
    Activity shown; // null while the app is in the background or streams
    AlertDialog dialog;
    private Preference entry; // while the settings are there

    private AccountScreens(Activity activity, Account account) {
        Context app = activity.getApplicationContext();
        page = new AccountPage(account, () -> Internet.allowed(app), () -> SystemClock.elapsedRealtime() / 1000, this::refresh);
        activity.getApplication().registerActivityLifecycleCallbacks(this);
    }

    /** Null while this product has no mailbox: then nothing of the account is visible. */
    static AccountScreens of(Activity activity) {
        if (instance == null) {
            Account account = AccountHosts.account(activity);
            if (account.available()) {
                instance = new AccountScreens(activity, account);
            }
        }
        return instance;
    }

    // The first screen may be in front already, or about to be
    private void watch(Activity activity) {
        focused(activity);
        activity.getWindow().getDecorView().getViewTreeObserver().addOnWindowFocusChangeListener(focus -> focused(activity));
    }

    private void focused(Activity activity) {
        if (shown == null && activity.hasWindowFocus()) {
            onActivityResumed(activity);
        }
    }

    /** At the top of the settings. */
    public static void addTo(PreferenceScreen settings, Activity activity) {
        ListPosition.keep(activity, android.R.id.list); // also without an account
        AccountScreens screens = of(activity);
        if (screens == null) {
            return;
        }
        PreferenceCategory category = new PreferenceCategory(activity);
        category.setTitle(R.string.remote_ultra_account_title);
        category.setOrder(-1);
        settings.addPreference(category);
        Preference open = new Preference(activity);
        open.setTitle(R.string.remote_ultra_account_open);
        open.setSummary(screens.page.summary());
        open.setIntent(new Intent(activity, AccountActivity.class));
        category.addPreference(open);
        screens.entry = open;
        screens.watch(activity);
    }

    /** Below "Searching for hosts", which goes when there is a computer. */
    public static void addTo(RelativeLayout emptyList, Activity activity) {
        ListPosition.keep(activity, R.id.fragmentView); // also without an account
        AccountScreens screens = of(activity);
        if (screens == null) {
            return;
        }
        Button line = new Button(activity, null, android.R.attr.borderlessButtonStyle) {
            @Override
            public void onWindowFocusChanged(boolean hasWindowFocus) {
                super.onWindowFocusChanged(hasWindowFocus);
                setText(screens.page.invitation()); // the person may come from the account
            }
        };
        line.setText(screens.page.invitation());
        line.setAllCaps(false);
        line.setOnClickListener(view -> activity.startActivity(new Intent(activity, AccountActivity.class)));
        // From the top down, as something below a centered text would lie on it
        View text = emptyList.getChildAt(1);
        text.setId(View.generateViewId());
        ((RelativeLayout.LayoutParams) text.getLayoutParams()).removeRule(RelativeLayout.CENTER_VERTICAL);
        RelativeLayout.LayoutParams place = new RelativeLayout.LayoutParams(RelativeLayout.LayoutParams.WRAP_CONTENT, RelativeLayout.LayoutParams.WRAP_CONTENT);
        place.addRule(RelativeLayout.BELOW, text.getId());
        place.addRule(RelativeLayout.CENTER_HORIZONTAL);
        emptyList.addView(line, place);
        emptyList.setTranslationZ(1); // the list, which is empty, would get the touches
        screens.watch(activity);
    }

    private void refresh() {
        if (entry != null) {
            entry.setSummary(page.summary());
        }
        if (shown instanceof AccountActivity) {
            ((AccountActivity) shown).refresh();
        }
        else if (shown != null && page.hasSheet()) {
            shown.startActivity(new Intent(shown, AccountActivity.class));
            return;
        }
        AccountPage.Message message = shown == null || dialog != null ? null : page.message();
        if (message != null) {
            show(message);
        }
    }

    private void show(AccountPage.Message message) {
        AlertDialog.Builder builder = new AlertDialog.Builder(shown).setMessage(message.text().apply(shown::getString)).setCancelable(message.question())
                .setPositiveButton(message.question() ? R.string.yes : android.R.string.ok, (closed, button) -> close(message, true))
                .setOnCancelListener(closed -> close(message, false));
        if (message.question()) {
            builder.setNegativeButton(R.string.no, (closed, button) -> close(message, false));
        }
        dialog = builder.show();
        hideOtherApps(dialog.getWindow());
        // Not on a notice: before Android 12 an app that dims the screen would make it impossible to close
        dialog.getWindow().getDecorView().setFilterTouchesWhenObscured(message.question());
        // It may come at any moment: a tap or a key that was meant for something else must not answer it
        Button answer = dialog.getButton(AlertDialog.BUTTON_POSITIVE);
        answer.setEnabled(false);
        answer.postDelayed(() -> answer.setEnabled(true), 500);
        View first = message.question() ? dialog.getButton(AlertDialog.BUTTON_NEGATIVE) : dialog.findViewById(android.R.id.message);
        first.setFocusable(true);
        first.post(first::requestFocus); // before it has a size it can't get it
    }

    /** Before Android 12 their windows still show. */
    static void hideOtherApps(Window window) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            window.setHideOverlayWindows(true);
        }
    }

    /** Keeps the content between the bars of the system, the camera and the keyboard, and not too wide to read. */
    static void fit(Activity activity, View root) {
        root.setOnApplyWindowInsetsListener((view, insets) -> {
            int side = Math.max(0, Math.round((activity.getResources().getConfiguration().screenWidthDp - WIDEST_DP) *
                    activity.getResources().getDisplayMetrics().density) / 2);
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
    }

    /** covered: says why the window ignored this touch, which came through one of another app. */
    static void explain(View covered, MotionEvent touch) {
        if ((touch.getFlags() & MotionEvent.FLAG_WINDOW_IS_OBSCURED) != 0) {
            covered.setVisibility(View.VISIBLE);
        }
        else if (touch.getActionMasked() == MotionEvent.ACTION_UP) { // not before, as it moves what is under the finger
            covered.setVisibility(View.GONE);
        }
    }

    private void close(AccountPage.Message message, boolean yes) {
        dialog = null;
        message.closed().accept(yes);
        refresh();
    }

    @Override
    public void onActivityResumed(Activity activity) {
        if (!(activity instanceof Game) && !(activity instanceof ShortcutTrampoline)) {
            shown = activity;
            refresh();
        }
    }

    @Override
    public void onActivityPaused(Activity activity) {
        if (shown == activity) {
            shown = null;
            if (dialog != null) {
                dialog.dismiss(); // not answered: it comes back
                dialog = null;
            }
        }
    }

    @Override
    public void onActivityCreated(Activity activity, Bundle state) {}

    @Override
    public void onActivityStarted(Activity activity) {}

    @Override
    public void onActivityStopped(Activity activity) {}

    @Override
    public void onActivitySaveInstanceState(Activity activity, Bundle state) {}

    @Override
    public void onActivityDestroyed(Activity activity) {
        if (entry != null && entry.getContext() == activity) {
            entry = null;
        }
    }
}
