package com.limelight.remote_ultra;

import android.content.Intent;
import android.widget.Toast;

import com.limelight.R;

/** Tells a person with limited access what they may do, once: a stream that comes back only says what changed. */
final class GuestNotice {
    // In the stream's intent, which every way to bring the stream back copies
    private static final String EXTRA_TOLD = "RemoteUltraAccessTold";

    private final GameHooks hooks;

    GuestNotice(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onConnected() {
        Intent stream = hooks.game.getIntent();
        String access = hooks.conn.remoteUltraAccess;
        int text = text(access, stream.getStringExtra(EXTRA_TOLD));
        if (text != 0) {
            stream.putExtra(EXTRA_TOLD, access);
            Toast.makeText(hooks.game, text, Toast.LENGTH_LONG).show();
        }
    }

    /**
     * @param access what the host said, or null
     * @param told the access that this stream's user was already told, or null
     * @return 0 for nothing to say
     */
    static int text(String access, String told) {
        if (access == null || access.equals(told)) {
            return 0;
        }
        switch (access) {
            case "view": return R.string.remote_ultra_view_only;
            case "gamepad": return R.string.remote_ultra_gamepad_only;
            default: return 0;
        }
    }
}
