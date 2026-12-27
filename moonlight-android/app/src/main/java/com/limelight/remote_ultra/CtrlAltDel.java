package com.limelight.remote_ultra;

import android.widget.Toast;

import com.limelight.LimeLog;
import com.limelight.R;
import com.limelight.nvstream.http.NvHTTP;

import java.io.IOException;

import okhttp3.Request;
import okhttp3.RequestBody;
import okhttp3.Response;

/** The menu entry that asks a Windows host to press Ctrl+Alt+Del, which no client can send as keys. */
final class CtrlAltDel {
    private final GameHooks hooks;

    CtrlAltDel(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onCreate() {
        hooks.menu.add(() -> isOffered(hooks.conn.remoteUltraCtrlAltDel, hooks.conn.remoteUltraAccess)
                ? new StreamMenu.Entry(hooks.game.getString(R.string.remote_ultra_ctrl_alt_del), this::send) : null);
    }

    /** @param access what the host allows this device, or null for everything */
    static boolean isOffered(boolean supported, String access) {
        return supported && access == null;
    }

    private void send() {
        new Thread(() -> {
            try {
                NvHTTP http = hooks.conn.openHttp();
                if (press(new ClipboardWorker.Host(http::getPinnedClient, http.getHttpsUrl(true)), hooks.conn.getRiKey().getEncoded())) {
                    return;
                }
            } catch (IOException | RuntimeException e) {
                LimeLog.warning("Ctrl+Alt+Del not sent: " + e.getClass().getSimpleName());
            }
            hooks.game.runOnUiThread(() -> {
                if (!hooks.game.isFinishing()) {
                    Toast.makeText(hooks.game, R.string.remote_ultra_ctrl_alt_del_refused, Toast.LENGTH_LONG).show();
                }
            });
        }).start();
    }

    /** False when the host refuses. riKey: the 16 bytes of the stream's remote input key. */
    static boolean press(ClipboardWorker.Host host, byte[] riKey) throws IOException {
        Request request = new Request.Builder()
                .url(host.url().newBuilder().encodedPath("/remote-ultra/ctrl-alt-del").build())
                .header("X-Remote-Ultra-Session", ClipboardWorker.sessionToken(riKey))
                .post(RequestBody.create(new byte[0], null))
                .build();
        try (Response response = host.client().get().newBuilder().followRedirects(false).build().newCall(request).execute()) {
            return response.code() == 204;
        }
    }
}
