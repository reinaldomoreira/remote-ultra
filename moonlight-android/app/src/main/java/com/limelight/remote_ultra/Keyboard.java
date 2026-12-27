package com.limelight.remote_ultra;

import android.content.Context;
import android.graphics.Rect;
import android.hardware.input.InputManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.FrameLayout;

import com.limelight.Game;
import com.limelight.R;
import com.limelight.nvstream.input.KeyboardPacket;
import com.limelight.nvstream.jni.MoonBridge;
import com.limelight.ui.StreamView;

/** Keys that Android reports ambiguously, shortcuts as the host's system has them, text entry and the bar of extra keys. */
public class Keyboard {
    private final GameHooks hooks;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final KeySender sender = new KeySender(new KeySender.Output() {
        @Override
        public void key(int key, boolean down, byte modifiers, byte flags) {
            hooks.conn.sendKeyboardInput((short) (0x8000 | key),
                    down ? KeyboardPacket.KEY_DOWN : KeyboardPacket.KEY_UP, modifiers, flags);
        }

        @Override
        public void text(String text) {
            hooks.conn.sendUtf8Text(text);
        }

        @Override
        public void startTimer() {
            handler.postDelayed(Keyboard.this.sender::onTimer, KeySender.WINDOW_MS);
        }

        @Override
        public void onBarModifiersChanged() {
            bar.refresh(host());
        }
    });

    private TextConnection connection; // the one that typed the text that is not finished
    private KeyBar bar;
    private boolean barWanted;
    private boolean barAlone; // asked for, so it stays without the on-screen keyboard
    private boolean onScreenKeyboard;
    private int lastDevice; // shortcut: with two hardware keyboards at once only this one's keys come up when it goes

    // The release of a key may never come, or no longer be recognized
    private final InputManager.InputDeviceListener deviceListener = new InputManager.InputDeviceListener() {
        @Override
        public void onInputDeviceAdded(int deviceId) {}

        @Override
        public void onInputDeviceRemoved(int deviceId) {
            if (deviceId == lastDevice) {
                sender.releaseDevice();
            }
        }

        @Override
        public void onInputDeviceChanged(int deviceId) {
            onInputDeviceRemoved(deviceId);
        }
    };

    Keyboard(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onCreate() {
        hooks.menu.add(() -> new StreamMenu.Entry(hooks.game.getString(barWanted ? R.string.remote_ultra_hide_keys : R.string.remote_ultra_show_keys), this::toggleBar));
        bar = new KeyBar(hooks.game, this, sender);
        bar.setVisibility(View.GONE);
        bar.setElevation(2 * hooks.game.getResources().getDisplayMetrics().density); // over the on-screen gamepad and the menu's handle
        hooks.game.addContentView(bar, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM));
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            // In a split screen no other view is told
            hooks.game.getWindow().getDecorView().setOnApplyWindowInsetsListener((view, insets) -> {
                final WindowInsets rest = view.onApplyWindowInsets(insets);
                // The navigation bar too: in a split screen it stays visible, over what we draw
                onScreenKeyboardChanged(rest.isVisible(WindowInsets.Type.ime()),
                        rest.getInsets(WindowInsets.Type.ime() | WindowInsets.Type.navigationBars()).bottom);
                return rest;
            });
        }
        else {
            bar.getViewTreeObserver().addOnGlobalLayoutListener(() -> {
                final Rect visible = new Rect();
                bar.getWindowVisibleDisplayFrame(visible);
                final int[] window = new int[2];
                bar.getRootView().getLocationOnScreen(window);
                final int covered = window[1] + bar.getRootView().getHeight() - visible.bottom;
                // Less is a navigation bar, which the bar is above already
                final boolean keyboard = covered > bar.getRootView().getHeight() / 5;
                onScreenKeyboardChanged(keyboard, keyboard ? covered : 0);
            });
        }
        // Clicks come from any thread
        hooks.conn.clickListener = () -> {
            if (Looper.myLooper() == handler.getLooper()) {
                sender.onClick();
            }
            else {
                handler.post(sender::onClick); // shortcut: after this click, wait for it if such clicks come with a keyboard
            }
            handler.post(this::finishText);
        };
        inputManager().registerInputDeviceListener(deviceListener, handler);
    }

    private InputManager inputManager() {
        return (InputManager) hooks.game.getSystemService(Context.INPUT_SERVICE);
    }

    /** UI thread, while the stream still runs. */
    public void releaseAll() {
        sender.releaseAll();
    }

    void onStop() {
        inputManager().unregisterInputDeviceListener(deviceListener);
    }

    /** On a change upstream forgets which modifiers are down. */
    void onWindowFocusChanged() {
        sender.releaseAll();
        if (bar != null) {
            updateBar(); // picture-in-picture has no focus and no room for it
        }
    }

    /** UI thread. */
    public void showKeyboard() {
        hooks.streamView.requestFocus();
        ((InputMethodManager) hooks.game.getSystemService(Context.INPUT_METHOD_SERVICE)).showSoftInput(hooks.streamView, 0);
    }

    /** UI thread. The bar comes and goes with the on-screen keyboard; this shows it alone, or closes it. */
    public void toggleBar() {
        barWanted = !barWanted;
        barAlone = barWanted;
        updateBar();
    }

    private void updateBar() {
        final boolean show = barWanted && hooks.game.hasWindowFocus();
        if (!show) {
            sender.releaseBar();
        }
        bar.refresh(host());
        bar.setVisibility(show ? View.VISIBLE : View.GONE);
    }

    private void onScreenKeyboardChanged(boolean visible, int margin) {
        final FrameLayout.LayoutParams params = (FrameLayout.LayoutParams) bar.getLayoutParams();
        if (params.bottomMargin != margin) {
            params.bottomMargin = margin;
            bar.setLayoutParams(params);
        }
        if (visible != onScreenKeyboard) {
            onScreenKeyboard = visible;
            barWanted = visible || barAlone;
            updateBar();
        }
    }

    /** Key down, repeat or up, before upstream translates it. True: we sent it or dropped it. */
    public boolean onKey(KeyEvent event, byte modifiers) {
        if (hooks.conn == null) {
            return false;
        }
        int key = KeyMap.fromScanCode(event.getScanCode());
        byte flags = 0;
        if (key == 0) {
            key = hooks.game.keyboardTranslator.translate(event.getKeyCode(), event.getDeviceId()) & 0xFF;
            if (!hooks.game.keyboardTranslator.hasNormalizedMapping(event.getKeyCode(), event.getDeviceId())) {
                flags = MoonBridge.SS_KBE_FLAG_NON_NORMALIZED;
            }
        }
        if (key == 0) {
            finishText(); // upstream sends it as text
            return false;
        }

        final KeyMap.Os host = host();
        key = KeyMap.swapForHost(key, host);
        final boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
        final int meta = event.getMetaState();
        modifiers = KeyMap.swapForHost(modifiers,
                (meta & KeyEvent.META_CTRL_LEFT_ON) != 0, (meta & KeyEvent.META_CTRL_RIGHT_ON) != 0, host);
        if ((event.getFlags() & KeyEvent.FLAG_SOFT_KEYBOARD) != 0) {
            onSoftKey(key, down, flags, modifiers);
        }
        else if (!down) {
            sender.releaseDevice(key);
        }
        else if (event.getRepeatCount() == 0) { // the host repeats keys itself
            if (KeyMap.modifierOf(key) != KeyboardPacket.MODIFIER_SHIFT) {
                finishText();
            }
            lastDevice = event.getDeviceId();
            sender.pressDevice(key, flags, modifiers, host);
        }
        return true;
    }

    /** After finishText Android drops what the on-screen keyboard still sends, so that comes last and no key waits for its release. */
    private void onSoftKey(int key, boolean down, byte flags, byte modifiers) {
        if (KeyMap.modifierOf(key) == 0) {
            if (down) {
                sender.tap(key, flags, modifiers);
            }
        }
        else if (down) {
            sender.press(KeySender.SOFT, key, flags, modifiers);
        }
        else {
            sender.release(KeySender.SOFT, key);
        }
        if (!sender.holdsAny(KeySender.SOFT)) {
            finishText();
        }
    }

    /** What the on-screen keyboard is told about the stream. Null, as in a plain view, when there is none. */
    public static InputConnection createInputConnection(StreamView view, EditorInfo outAttrs) {
        final Keyboard keyboard = ((Game) view.getContext()).remoteUltra.keyboard;
        if (keyboard.hooks.conn == null) {
            return null;
        }
        if (keyboard.sender.holdsAny(KeySender.SOFT)) { // the old connection can't release them any more
            keyboard.sender.releaseHolder(KeySender.SOFT);
            keyboard.hooks.game.modifierFlags = 0;
        }
        return new TextConnection(view, keyboard, new TextMirror(keyboard.sender), outAttrs);
    }

    /** True when nobody knows any more what the host's text is. */
    boolean typed(TextConnection typing, TextMirror mirror, String text, int cursor) {
        final boolean shortcut = sender.isShortcut();
        mirror.update(text, cursor, host());
        final boolean finished = !mirror.isEmpty() && (shortcut || text.contains("\n") || text.contains("\t")); // the cursor may be elsewhere now
        // Not set when it is created: Android also creates some that it never uses
        connection = finished ? null : typing;
        return finished;
    }

    void tap(int key) {
        finishText();
        sender.tap(key);
    }

    void hold(int key) {
        finishText();
        sender.press(KeySender.BAR, key, (byte) 0, (byte) 0);
    }

    void cycleBarModifier(int key) {
        finishText(); // the next letter must not count as part of the last word
        sender.cycleBarModifier(key);
    }

    private void finishText() {
        if (connection != null) {
            final TextConnection finished = connection;
            connection = null;
            finished.restart();
        }
    }

    private KeyMap.Os host() {
        return KeyMap.hostOs(hooks.conn.remoteUltraPlatform);
    }
}
