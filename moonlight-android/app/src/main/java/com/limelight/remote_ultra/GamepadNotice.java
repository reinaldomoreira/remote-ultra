package com.limelight.remote_ultra;

import android.content.Context;
import android.content.Intent;
import android.hardware.input.InputManager;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

import com.limelight.R;
import com.limelight.binding.input.ControllerHandler;

/** Tells a person with a gamepad, once per stream, that the host can't take it. */
public final class GamepadNotice implements InputManager.InputDeviceListener {
    // In the stream's intent, which every way to bring the stream back copies
    private static final String EXTRA_TOLD = "RemoteUltraGamepadTold";

    private final GameHooks hooks;
    private boolean connected;

    GamepadNotice(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onConnected() {
        connected = true;
        inputManager().registerInputDeviceListener(this, new Handler(Looper.getMainLooper()));
        check();
    }

    void onStop() {
        connected = false;
        inputManager().unregisterInputDeviceListener(this);
    }

    /** Any thread: a gamepad came that Android itself does not know, so it tells no listener. */
    public void onUsbGamepadAdded() {
        hooks.game.runOnUiThread(this::check);
    }

    @Override
    public void onInputDeviceAdded(int deviceId) {
        check();
    }

    @Override
    public void onInputDeviceRemoved(int deviceId) {}

    @Override
    public void onInputDeviceChanged(int deviceId) {}

    private void check() {
        Intent stream = hooks.game.getIntent();
        if (!connected || stream.getBooleanExtra(EXTRA_TOLD, false)) {
            return;
        }
        int text = text(hooks.conn.remoteUltraGamepads, hooks.conn.remoteUltraAccess);
        if (text != 0 && ControllerHandler.getAttachedControllerMask(hooks.game) != 0) {
            stream.putExtra(EXTRA_TOLD, true);
            Toast.makeText(hooks.game, text, Toast.LENGTH_LONG).show();
        }
    }

    private InputManager inputManager() {
        return (InputManager) hooks.game.getSystemService(Context.INPUT_SERVICE);
    }

    /**
     * @param gamepads what the host said about its gamepads, or null
     * @param access what the host allows this device, or null; who may only view is told that instead
     * @return 0 for nothing to say
     */
    static int text(String gamepads, String access) {
        if (gamepads == null || "view".equals(access)) {
            return 0;
        }
        switch (gamepads) {
            case "no-driver": return R.string.remote_ultra_no_gamepad_driver;
            case "unsupported": return R.string.remote_ultra_no_gamepads_on_mac;
            default: return 0;
        }
    }
}
