package com.limelight.remote_ultra;

import android.app.Activity;
import android.app.Service;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.res.Configuration;
import android.net.Uri;
import android.os.Bundle;
import android.os.IBinder;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.TextView;

import com.limelight.BuildConfig;
import com.limelight.PcView;
import com.limelight.R;
import com.limelight.computers.ComputerManagerService;
import com.limelight.utils.HelpLauncher;
import com.limelight.utils.UiHelper;

import java.util.function.BiFunction;

/**
 * Shows an {@link Invite}. Any app and any website can open it: it takes only the link, and nothing happens before the person
 * presses a button.
 */
public final class InviteActivity extends Activity {
    private static final int TOO_EARLY_MS = 500;

    /** Null while this product has no page for invitations or no mailbox. */
    static BiFunction<Context, byte[], Invite> invites = AccountHosts.hasInvitations() ? AccountHosts::invite : null;

    /** What stays when Android makes a new activity, as for a dark screen. The service has the list of computers. */
    private static final class Request implements ServiceConnection {
        private final Context app;
        final Invite invite;

        Request(Context app, Invite invite) {
            this.app = app;
            this.invite = invite;
            app.bindService(new Intent(app, ComputerManagerService.class), this, Service.BIND_AUTO_CREATE);
        }

        void leave() {
            invite.listen(() -> {});
            invite.stop();
            if (invite.state().equals("adding")) {
                invite.listen(() -> app.unbindService(this));
            }
            else {
                app.unbindService(this);
            }
        }

        @Override
        public void onServiceConnected(ComponentName name, IBinder service) {}

        @Override
        public void onServiceDisconnected(ComponentName name) {}
    }

    private final Runnable allowMain = () -> findViewById(R.id.remoteUltraInviteMain).setEnabled(true);
    private Request request; // null if the link is not valid
    private String error;
    private View covered;

    /** For what the person typed as the address of a computer. False if it is no invitation. */
    public static boolean open(Activity activity, String typed) {
        if (invites == null || !isMeantAsInvite(typed)) {
            return false;
        }
        activity.startActivity(new Intent(activity, InviteActivity.class).setData(Uri.parse(typed)));
        return true;
    }

    /** Also a damaged link, to say so. */
    static boolean isMeantAsInvite(String typed) {
        return !errorOf(typed).equals("bad_code") || typed.contains("/invite/") || typed.startsWith(BuildConfig.INVITE_SCHEME + ":");
    }

    private static String errorOf(String link) {
        try {
            AccountFormat.readInvite(link);
            return "";
        } catch (AccountFormat.Refusal refusal) {
            return refusal.code;
        }
    }

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        if (invites == null) {
            finish();
            return;
        }
        AccountScreens.hideOtherApps(getWindow());
        getWindow().getDecorView().setFilterTouchesWhenObscured(true); // see dispatchTouchEvent()
        UiHelper.setLocale(this);
        setTitle(R.string.remote_ultra_invite_title);
        setContentView(R.layout.remote_ultra_invite);
        UiHelper.notifyNewRootView(this);
        AccountScreens.fit(this, findViewById(R.id.remoteUltraInvite));
        covered = findViewById(R.id.remoteUltraInviteCovered);

        request = (Request) getLastNonConfigurationInstance();
        if (request == null) {
            read();
        }
        else {
            request.invite.listen(this::refresh);
        }
        refresh();
        waitForTheEye();
    }

    /** Another link, while this one is in front. Any website can send one: it must not end a request. */
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (invites != null && (request == null || !request.invite.isUnderWay())) {
            setIntent(intent);
            leave();
            read();
            refresh();
            waitForTheEye();
        }
    }

    /** The phone turned. */
    @Override
    public void onConfigurationChanged(Configuration changed) {
        super.onConfigurationChanged(changed);
        if (invites != null) {
            UiHelper.setLocale(this); // before Android 13 the change brings the language of the phone back
            findViewById(R.id.remoteUltraInvite).requestApplyInsets();
            refresh();
        }
    }

    @Override
    public Object onRetainNonConfigurationInstance() {
        Request kept = request;
        request = null;
        return kept;
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        leave();
    }

    private void leave() {
        if (request != null) {
            request.leave();
            request = null;
        }
    }

    /** The window ignores touches through one of another app, and this says why. */
    @Override
    public boolean dispatchTouchEvent(MotionEvent touch) {
        boolean handled = super.dispatchTouchEvent(touch);
        if (covered != null) {
            AccountScreens.explain(covered, touch);
        }
        return handled;
    }

    private void read() {
        String link = getIntent().getDataString();
        error = errorOf(link == null ? "" : link);
        if (error.isEmpty()) {
            request = new Request(getApplicationContext(), invites.apply(this, AccountFormat.readInvite(link)));
            request.invite.listen(this::refresh);
        }
    }

    /** It may come at any moment: a tap or a key that was meant for something else must not ask. */
    private void waitForTheEye() {
        Button main = findViewById(R.id.remoteUltraInviteMain);
        main.setEnabled(false);
        main.removeCallbacks(allowMain); // of the link before
        main.postDelayed(allowMain, TOO_EARLY_MS);
    }

    private void refresh() {
        if (request == null) {
            showText(getString(error.equals("unknown_version") ? R.string.remote_ultra_invite_unknown_version : R.string.remote_ultra_invite_bad_code), false, "");
            button(R.id.remoteUltraInviteMain, 0, null);
            button(R.id.remoteUltraInviteGuide, 0, null);
            button(R.id.remoteUltraInviteClose, R.string.remote_ultra_invite_close, this::finish);
            return;
        }
        Invite invite = request.invite;
        String state = invite.state();
        showText(textOf(invite), invite.isUnderWay(), state.equals("number") ? invite.number() : "");
        if (state.equals("reached") || state.equals("unreachable")) {
            button(R.id.remoteUltraInviteMain, R.string.remote_ultra_invite_computers, () -> {
                startActivity(new Intent(this, PcView.class).addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP));
                finish();
            });
        }
        else if (invite.isUnderWay() || state.equals("no_address") || state.equals("other_certificate")) {
            button(R.id.remoteUltraInviteMain, 0, null);
        }
        else {
            button(R.id.remoteUltraInviteMain, state.isEmpty() ? R.string.remote_ultra_invite_ask : R.string.remote_ultra_invite_ask_again, invite::ask);
        }
        button(R.id.remoteUltraInviteGuide, state.equals("unreachable") || state.equals("no_address") ? R.string.remote_ultra_invite_guide : 0,
                () -> HelpLauncher.launchUrl(this, BuildConfig.HOMEPAGE + "/blob/main/docs/remote-access.md"));
        button(R.id.remoteUltraInviteClose, state.isEmpty() || state.equals("asking") || state.equals("number") ? R.string.remote_ultra_account_cancel : R.string.remote_ultra_invite_close, this::finish);
    }

    private void showText(String message, boolean waits, String digits) {
        TextView text = findViewById(R.id.remoteUltraInviteText), number = findViewById(R.id.remoteUltraInviteNumber);
        text.setText(message);
        text.setKeepScreenOn(waits); // the other person takes a while
        number.setText(digits);
        number.setContentDescription(AccountPage.spelled(digits));
        number.setVisibility(digits.isEmpty() ? View.GONE : View.VISIBLE);
    }

    /** text: 0 to hide it. */
    private void button(int id, int text, Runnable action) {
        Button button = findViewById(id);
        button.setVisibility(text == 0 ? View.GONE : View.VISIBLE);
        if (text != 0) {
            button.setText(text);
            button.setOnClickListener(view -> action.run());
        }
    }

    private String textOf(Invite invite) {
        return switch (invite.state()) {
            case "" -> getString(R.string.remote_ultra_invite_warning, invite.ownName());
            case "asking" -> getString(R.string.remote_ultra_invite_asking) +
                    (invite.isServerSilent() ? "\n\n" + getString(R.string.remote_ultra_invite_server_silent) : "");
            case "number" -> getString(R.string.remote_ultra_invite_number);
            case "adding" -> getString(R.string.remote_ultra_invite_adding, invite.computer());
            case "reached" -> getString(R.string.remote_ultra_invite_reached, invite.computer());
            case "unreachable" -> getString(R.string.remote_ultra_invite_unreachable, invite.computer()) + "\n\n" + reason(invite);
            case "no_address" -> getString(R.string.remote_ultra_invite_no_address, invite.computer()) + "\n\n" + reason(invite) + "\n\n" +
                    getString(R.string.remote_ultra_invite_add_by_hand);
            case "other_certificate" -> getString(R.string.remote_ultra_invite_other_certificate, invite.computer());
            case "not_saved" -> getString(R.string.remote_ultra_invite_not_saved, invite.computer());
            case "refused" -> getString(R.string.remote_ultra_invite_refused);
            case "busy" -> getString(R.string.remote_ultra_invite_busy);
            case "nobody" -> getString(R.string.remote_ultra_invite_nobody);
            case "timed_out" -> getString(R.string.remote_ultra_invite_timed_out);
            case "no_server" -> getString(R.string.remote_ultra_invite_no_server);
            case "internet_off" -> getString(R.string.remote_ultra_invite_internet_off);
            default -> getString(R.string.remote_ultra_invite_ended);
        };
    }

    private String reason(Invite invite) {
        return getString(switch (invite.network()) {
            case "mapped" -> R.string.remote_ultra_invite_network_mapped;
            case "ipv6" -> R.string.remote_ultra_invite_network_ipv6;
            case "cgnat" -> R.string.remote_ultra_invite_network_cgnat;
            case "unmapped" -> R.string.remote_ultra_invite_network_unmapped;
            case "off" -> R.string.remote_ultra_invite_network_off;
            default -> R.string.remote_ultra_invite_network_unknown;
        });
    }
}
