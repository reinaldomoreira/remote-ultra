package com.limelight.remote_ultra;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.ProgressDialog;
import android.app.Service;
import android.content.ComponentName;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.view.WindowManager;

import com.limelight.Game;
import com.limelight.R;
import com.limelight.computers.ComputerManagerService;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvApp;
import com.limelight.nvstream.http.PairingManager;
import com.limelight.utils.ServerHelper;
import com.limelight.utils.UiHelper;

/** Looks for the host of a lost stream, wherever it answers now, and opens the stream again. */
public class ReopenActivity extends Activity {
    private static final String EXTRA_DEADLINE = "RemoteUltraReopenDeadline";
    private static final String EXTRA_NOT_BEFORE = "RemoteUltraReopenNotBefore";
    private static final String EXTRA_BITRATE = "RemoteUltraReopenBitrate";
    private static final String EXTRA_FULL_BITRATE = "RemoteUltraReopenFullBitrate";
    private static final String LEFT_AT = "leftAt";

    private final Handler handler = new Handler(Looper.getMainLooper());
    private Attempt attempt;
    private ProgressDialog progress;
    private Search search; // null while nothing is looked for
    private boolean failed;
    private long leftAt;

    /** @param stream what opened the lost stream's screen */
    static Intent intent(Context context, Intent stream, Attempt attempt) {
        return putAttempt(new Intent(context, ReopenActivity.class).putExtras(stream), attempt);
    }

    private static Intent putAttempt(Intent intent, Attempt attempt) {
        return intent.putExtra(EXTRA_DEADLINE, attempt.deadline)
                .putExtra(EXTRA_NOT_BEFORE, attempt.notBefore)
                .putExtra(EXTRA_BITRATE, attempt.bitrateKbps)
                .putExtra(EXTRA_FULL_BITRATE, attempt.fullBitrateKbps);
    }

    /** Makes the copy of a stream's intent open as a stream that the user chose: own quality, no attempt. */
    static void removeAttempt(Intent intent) {
        intent.removeExtra(EXTRA_DEADLINE);
        intent.removeExtra(EXTRA_NOT_BEFORE);
        intent.removeExtra(EXTRA_BITRATE);
        intent.removeExtra(EXTRA_FULL_BITRATE);
    }

    /** Null for a stream that the user opened. */
    static Attempt readAttempt(Intent intent) {
        if (!intent.hasExtra(EXTRA_DEADLINE)) {
            return null;
        }
        return new Attempt(intent.getLongExtra(EXTRA_DEADLINE, 0), intent.getLongExtra(EXTRA_NOT_BEFORE, 0),
                intent.getIntExtra(EXTRA_BITRATE, 0), intent.getIntExtra(EXTRA_FULL_BITRATE, 0));
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        UiHelper.setLocale(this);
        UiHelper.notifyNewRootView(this);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (savedInstanceState == null) {
            attempt = readAttempt(getIntent());
        }
        else {
            comeBack(savedInstanceState.getLong(LEFT_AT)); // Android ended the app meanwhile
        }
    }

    @Override
    protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putLong(LEFT_AT, SystemClock.elapsedRealtime());
    }

    @Override
    protected void onRestart() {
        super.onRestart();
        comeBack(leftAt);
    }

    /** The user is back in the app, and the times of the attempt may be long past. */
    private void comeBack(long leftAt) {
        long now = SystemClock.elapsedRealtime();
        attempt = Attempt.fresh(now);
        if (!failed && !Attempt.mayReturn(leftAt, now)) {
            finish();
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (failed || isFinishing()) {
            return; // the reason is on the screen, or the user came back too late
        }

        progress = new ProgressDialog(this);
        progress.setTitle(R.string.remote_ultra_reopening_title);
        progress.setMessage(getString(R.string.remote_ultra_reopening, getIntent().getStringExtra(Game.EXTRA_PC_NAME)));
        progress.setCanceledOnTouchOutside(false);
        progress.setButton(DialogInterface.BUTTON_NEGATIVE, getText(android.R.string.cancel), (dialog, which) -> finish());
        progress.setOnCancelListener(dialog -> finish());
        progress.show();

        long now = SystemClock.elapsedRealtime();
        long delay = attempt.delay(now);
        search = new Search();
        handler.postDelayed(search::start, delay);
        handler.postDelayed(() -> fail(getString(R.string.error_pc_offline)), delay + attempt.seekTimeout(now));
    }

    @Override
    protected void onStop() {
        leftAt = SystemClock.elapsedRealtime();
        stopSearch();
        super.onStop();
    }

    @Override
    public void finish() {
        // Not later: the list below starts its own search before our onStop, which would end that one too
        stopSearch();
        super.finish();
    }

    private void stopSearch() {
        handler.removeCallbacksAndMessages(null);
        if (search != null) {
            search.stop();
            search = null;
        }
        if (progress != null) {
            progress.dismiss();
            progress = null;
        }
    }

    private void fail(String message) {
        failed = true;
        stopSearch();
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        new AlertDialog.Builder(this)
                .setTitle(R.string.conn_error_title)
                .setMessage(message)
                .setCancelable(false)
                .setPositiveButton(android.R.string.ok, (dialog, which) -> finish())
                .show();
    }

    private void onHostFound(ComputerDetails host, ComputerManagerService.ComputerManagerBinder manager) {
        if (host.pairState != PairingManager.PairState.PAIRED) {
            fail(getString(R.string.scut_not_paired));
            return;
        }

        Intent stream = getIntent();
        NvApp app = new NvApp(stream.getStringExtra(Game.EXTRA_APP_NAME), stream.getIntExtra(Game.EXTRA_APP_ID, 0),
                stream.getBooleanExtra(Game.EXTRA_APP_HDR, false));
        Monitors.readExtras(stream, app);
        boolean isMonitor = Monitors.opensBesideRunningApp(app);

        if (host.runningGameId == 0 && !Attempt.mayStart(app.getAppName(), isMonitor)) {
            String name = app.getAppName() != null ? app.getAppName() : getString(R.string.remote_ultra_unnamed_app);
            fail(getString(R.string.remote_ultra_app_ended, name, host.name));
        }
        else if (host.runningGameId != 0 && host.runningGameId != app.getAppId() && !isMonitor) {
            fail(getString(R.string.remote_ultra_other_app, host.name)); // opening ours would end it
        }
        else {
            Intent game = new Intent(this, Game.class).putExtras(stream);
            game.removeExtra(Game.EXTRA_SERVER_CERT); // left out below for a host that needs none
            game.putExtras(ServerHelper.createStartIntent(this, app, host, manager));
            startActivity(putAttempt(game, attempt));
            finish();
        }
    }

    /** All on the UI thread but for what waits for the service. */
    private class Search implements ServiceConnection {
        private ComputerManagerService.ComputerManagerBinder manager; // null until it polls
        private boolean bound;

        void start() {
            bound = bindService(new Intent(ReopenActivity.this, ComputerManagerService.class), this, Service.BIND_AUTO_CREATE);
        }

        void stop() {
            if (manager != null) {
                manager.stopPolling();
                manager = null;
            }
            if (bound) {
                unbindService(this);
                bound = false;
            }
        }

        @Override
        public void onServiceConnected(ComponentName name, IBinder binder) {
            ComputerManagerService.ComputerManagerBinder service = (ComputerManagerService.ComputerManagerBinder) binder;
            String uuid = getIntent().getStringExtra(Game.EXTRA_PC_UUID);
            new Thread(() -> {
                service.waitForReady();
                boolean known = service.getComputer(uuid) != null;
                service.invalidateStateForComputer(uuid); // the last answer may be older than the outage
                runOnUiThread(() -> {
                    if (search != this) {
                        return;
                    }
                    if (!known) {
                        fail(getString(R.string.scut_pc_not_found));
                        return;
                    }
                    manager = service;
                    manager.startPolling(host -> {
                        if (host.state == ComputerDetails.State.ONLINE && host.uuid.equalsIgnoreCase(uuid)) {
                            runOnUiThread(() -> {
                                if (search == this) {
                                    onHostFound(host, service);
                                }
                            });
                        }
                    });
                });
            }).start();
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            manager = null;
        }
    }
}
