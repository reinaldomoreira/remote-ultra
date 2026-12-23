package com.limelight.remote_ultra;

import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.preference.PreferenceManager;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.InputMethodManager;
import android.widget.ArrayAdapter;
import android.widget.TextView;

import com.limelight.Game;
import com.limelight.LimeLog;
import com.limelight.R;
import com.limelight.nvstream.StreamConfiguration;
import com.limelight.nvstream.http.NvApp;

import org.xmlpull.v1.XmlPullParserException;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Objects;
import java.util.function.Supplier;

/**
 * The menu over the stream and its quality line. The menu is a dialog: while it is open Android itself gives it the keys,
 * touches and mouse, and frees a captured mouse. Closed, only the handle takes touches.
 */
public class StreamMenu {
    private static final String PREF_QUALITY = "remote_ultra_quality";
    private static final int SILENCE_MS = 3000;

    /** The title is shown as it is; the action runs on the UI thread while the menu closes. */
    public record Entry(String title, Runnable action) {
        @Override
        public String toString() { // what the list shows
            return title;
        }
    }

    private final GameHooks hooks;
    private final List<Supplier<Entry>> added = new ArrayList<>();
    private final Quality quality = new Quality();
    private final Runnable onSilence = () -> {
        quality.onSilence();
        showQuality(0);
    };

    private ViewGroup layer; // null until onCreate
    private TextView qualityView;
    private SharedPreferences prefs;
    private AlertDialog dialog;
    private ArrayAdapter<Entry> entries;
    private List<NvApp> monitors = new ArrayList<>();
    private String resolution;
    private boolean inPictureInPicture;
    private boolean keyboardWanted;

    StreamMenu(GameHooks hooks) {
        this.hooks = hooks;
    }

    /** Adds an entry above "Disconnect". Asked on the UI thread each time the menu opens; null leaves it out. */
    public void add(Supplier<Entry> entry) {
        added.add(entry);
    }

    void onCreate() {
        prefs = PreferenceManager.getDefaultSharedPreferences(hooks.game);
        layer = hooks.game.findViewById(R.id.remoteUltraLayer);
        hooks.game.getLayoutInflater().inflate(R.layout.remote_ultra_stream_menu, layer);
        layer.findViewById(R.id.remoteUltraMenuHandle).setOnClickListener(view -> open());
        qualityView = layer.findViewById(R.id.remoteUltraQuality);
        qualityView.setVisibility(prefs.getBoolean(PREF_QUALITY, false) ? View.VISIBLE : View.GONE);
        layer.setVisibility(View.VISIBLE);
    }

    void onConnected() {
        loadMonitors();
    }

    void onStop() {
        close();
        if (layer != null) {
            layer.removeCallbacks(onSilence);
        }
    }

    void onWindowFocusChanged(boolean hasFocus) {
        if (hasFocus && keyboardWanted) {
            keyboardWanted = false;
            // After Android moved the input to the stream too
            layer.post(() -> ((InputMethodManager) hooks.game.getSystemService(Context.INPUT_METHOD_SERVICE))
                    .showSoftInput(hooks.streamView, 0));
        }
    }

    /** In picture-in-picture nothing of ours may cover the small picture. */
    public void onPictureInPicture(boolean active) {
        inPictureInPicture = active;
        if (layer != null) {
            layer.setVisibility(active ? View.GONE : View.VISIBLE);
        }
        if (active) {
            close();
        }
    }

    /** False when there is no stream to show a menu for. */
    public boolean open() {
        if (layer == null || inPictureInPicture || hooks.game.isFinishing()) {
            return false;
        }
        if (dialog == null || !dialog.isShowing()) {
            entries = new ArrayAdapter<>(hooks.game, android.R.layout.simple_list_item_1, currentEntries());
            dialog = new AlertDialog.Builder(hooks.game)
                    .setAdapter(entries, (dialog, which) -> entries.getItem(which).action().run())
                    .create();
            dialog.getWindow().setGravity(Gravity.START | Gravity.CENTER_VERTICAL); // beside the handle
            dialog.show();
            loadMonitors(); // one may have been plugged in
        }
        return true;
    }

    private void close() {
        if (dialog != null) {
            dialog.dismiss();
        }
    }

    private List<Entry> currentEntries() {
        List<Entry> list = new ArrayList<>();
        int current = hooks.game.getIntent().getIntExtra(Game.EXTRA_APP_ID, StreamConfiguration.INVALID_APP_ID);
        for (NvApp monitor : monitors) {
            if (monitor.getAppId() == current) {
                list.add(new Entry(hooks.game.getString(R.string.remote_ultra_current_monitor, monitor.getAppName()), () -> {}));
            }
            else {
                list.add(new Entry(monitor.getAppName(), () -> switchTo(monitor)));
            }
        }
        boolean qualityShown = qualityView.getVisibility() == View.VISIBLE;
        list.add(new Entry(hooks.game.getString(qualityShown ? R.string.remote_ultra_hide_quality : R.string.remote_ultra_show_quality), () -> {
            qualityView.setVisibility(qualityShown ? View.GONE : View.VISIBLE);
            prefs.edit().putBoolean(PREF_QUALITY, !qualityShown).apply();
        }));
        // Android ignores it while the menu still has the focus
        list.add(new Entry(hooks.game.getString(R.string.remote_ultra_show_keyboard), () -> keyboardWanted = true));
        for (Supplier<Entry> supplier : added) {
            Entry entry = supplier.get();
            if (entry != null) {
                list.add(entry);
            }
        }
        list.add(new Entry(hooks.game.getString(R.string.remote_ultra_disconnect), hooks.game::finish));
        return list;
    }

    private void switchTo(NvApp monitor) {
        Intent intent = new Intent(hooks.game.getIntent())
                .putExtra(Game.EXTRA_APP_NAME, monitor.getAppName())
                .putExtra(Game.EXTRA_APP_ID, monitor.getAppId())
                .putExtra(Game.EXTRA_APP_HDR, monitor.isHdrSupported());
        Monitors.putExtras(intent, monitor);
        restart(intent);
    }

    /** The app list opened a stream while this one runs, which happens in picture-in-picture. */
    public void onNewIntent(Intent intent) {
        Intent old = hooks.game.getIntent();
        if (intent.getIntExtra(Game.EXTRA_APP_ID, 0) != old.getIntExtra(Game.EXTRA_APP_ID, 0) ||
                !Objects.equals(intent.getStringExtra(Game.EXTRA_PC_UUID), old.getStringExtra(Game.EXTRA_PC_UUID))) {
            restart(intent);
        }
    }

    private void restart(Intent intent) {
        // Finished first: there is one Game at a time, and a running one would only be brought to the front
        hooks.game.finish();
        hooks.game.startActivity(new Intent(intent).setFlags(0));
    }

    private void loadMonitors() {
        new Thread(() -> {
            List<NvApp> found = new ArrayList<>();
            try {
                for (NvApp app : hooks.conn.openHttp().getAppList()) {
                    if (app.isMonitor) {
                        found.add(app);
                    }
                }
            } catch (IOException | XmlPullParserException e) {
                LimeLog.warning("Could not read the host's monitors: " + e.getMessage());
                return;
            }
            hooks.game.runOnUiThread(() -> {
                if (found.toString().equals(monitors.toString())) {
                    return; // refilling an open menu would lose the selection of a keyboard
                }
                monitors = found;
                if (dialog != null && dialog.isShowing()) {
                    entries.clear();
                    entries.addAll(currentEntries());
                }
            });
        }).start();
    }

    /** Not on the UI thread, about once a second while pictures arrive. */
    public void onVideoStats(int width, int height, float shownFps, int framesLost, int framesTotal) {
        hooks.game.runOnUiThread(() -> {
            resolution = Quality.resolution(width, height);
            quality.onSecond(framesLost, framesTotal);
            showQuality(Math.round(shownFps));
            layer.removeCallbacks(onSilence);
            layer.postDelayed(onSilence, SILENCE_MS);
        });
    }

    private void showQuality(int fps) {
        qualityView.setText(hooks.game.getString(R.string.remote_ultra_quality, resolution, fps,
                hooks.game.getString(quality.isGood() ? R.string.remote_ultra_quality_good : R.string.remote_ultra_quality_reduced)));
    }
}
