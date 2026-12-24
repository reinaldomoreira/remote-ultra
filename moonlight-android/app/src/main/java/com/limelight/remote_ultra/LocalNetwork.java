package com.limelight.remote_ultra;

import android.Manifest;
import android.annotation.TargetApi;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.preference.PreferenceManager;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.RelativeLayout;
import android.widget.TextView;

import com.limelight.R;
import com.limelight.utils.UiHelper;

/**
 * From Android 17 on, the user decides whether an app that targets it may reach the local network. Without it only the
 * search for computers stops: those with an address on the internet still work. Our app does not target it yet, see
 * remote_ultra.gradle.
 */
public final class LocalNetwork {
    private static final String EXPLAINED = "remote_ultra_local_network_explained";
    private static final String REQUESTED = "remote_ultra_local_network_requested";

    private LocalNetwork() {}

    public static boolean blocked(Context context) {
        return Build.VERSION.SDK_INT >= Build.VERSION_CODES.CINNAMON_BUN
                && context.getApplicationInfo().targetSdkVersion >= Build.VERSION_CODES.CINNAMON_BUN
                && context.checkSelfPermission(Manifest.permission.ACCESS_LOCAL_NETWORK) != PackageManager.PERMISSION_GRANTED;
    }

    /** Why a known computer does not answer. */
    public static String offlineMessage(Context context) {
        return context.getString(blocked(context) ? R.string.remote_ultra_local_network_offline : R.string.error_pc_offline);
    }

    /** In the list of computers: asks before the first search, and from then on leaves it to a button. */
    public static void addTo(RelativeLayout emptyList, Activity activity) {
        if (!blocked(activity)) {
            return;
        }
        FrameLayout bar = new FrameLayout(activity) {
            @Override
            public void onWindowFocusChanged(boolean hasWindowFocus) {
                super.onWindowFocusChanged(hasWindowFocus);
                show(emptyList, this); // the person may come from Android's question or its settings
            }
        };
        bar.setId(View.generateViewId());
        UiHelper.applyStatusBarPadding(bar); // above the navigation buttons
        Button button = new Button(activity);
        button.setText(R.string.remote_ultra_local_network_allow);
        button.setAllCaps(false);
        button.setOnClickListener(view -> explain(activity, false));
        bar.addView(button, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER_HORIZONTAL));
        RelativeLayout.LayoutParams place = new RelativeLayout.LayoutParams(RelativeLayout.LayoutParams.MATCH_PARENT, RelativeLayout.LayoutParams.WRAP_CONTENT);
        place.addRule(RelativeLayout.ALIGN_PARENT_BOTTOM);
        View list = activity.findViewById(R.id.pcFragmentContainer);
        ((ViewGroup) list.getParent()).addView(bar, place);
        // The list ends above the bar, and at the bottom again once that is gone
        RelativeLayout.LayoutParams listPlace = (RelativeLayout.LayoutParams) list.getLayoutParams();
        listPlace.removeRule(RelativeLayout.ALIGN_PARENT_BOTTOM);
        listPlace.addRule(RelativeLayout.ABOVE, bar.getId());
        listPlace.alignWithParent = true;
        show(emptyList, bar);
        if (!PreferenceManager.getDefaultSharedPreferences(activity).getBoolean(EXPLAINED, false)) {
            explain(activity, false);
        }
    }

    private static void show(RelativeLayout emptyList, View bar) {
        boolean blocked = blocked(bar.getContext());
        bar.setVisibility(blocked ? View.VISIBLE : View.GONE);
        emptyList.findViewById(R.id.pcs_loading).setVisibility(blocked ? View.GONE : View.VISIBLE);
        ((TextView) emptyList.getChildAt(1)).setText(blocked ? R.string.remote_ultra_local_network_blocked : R.string.searching_pc);
    }

    /**
     * Any thread. Says why the access is needed and leads to Android's question, or to the settings once Android no longer asks.
     *
     * @param noAnswer whether to say first that a computer did not answer
     * @return false if there is access
     */
    public static boolean explain(Activity activity, boolean noAnswer) {
        if (!blocked(activity)) {
            return false;
        }
        activity.runOnUiThread(() -> showReason(activity, noAnswer));
        return true;
    }

    @TargetApi(Build.VERSION_CODES.CINNAMON_BUN)
    private static void showReason(Activity activity, boolean noAnswer) {
        if (activity.isFinishing() || activity.isDestroyed()) {
            return;
        }
        SharedPreferences prefs = PreferenceManager.getDefaultSharedPreferences(activity);
        prefs.edit().putBoolean(EXPLAINED, true).apply();
        boolean asks = !prefs.getBoolean(REQUESTED, false)
                || activity.shouldShowRequestPermissionRationale(Manifest.permission.ACCESS_LOCAL_NETWORK);
        String message = activity.getString(asks ? R.string.remote_ultra_local_network_reason : R.string.remote_ultra_local_network_settings);
        new AlertDialog.Builder(activity)
                .setTitle(R.string.remote_ultra_local_network_title)
                .setMessage(noAnswer ? activity.getString(R.string.remote_ultra_no_answer) + " " + message : message)
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(asks ? R.string.remote_ultra_continue : R.string.remote_ultra_open_settings, (dialog, which) -> {
                    if (asks) {
                        prefs.edit().putBoolean(REQUESTED, true).apply();
                        activity.requestPermissions(new String[] {Manifest.permission.ACCESS_LOCAL_NETWORK}, 0);
                    }
                    else {
                        activity.startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", activity.getPackageName(), null)));
                    }
                })
                .show();
    }
}
