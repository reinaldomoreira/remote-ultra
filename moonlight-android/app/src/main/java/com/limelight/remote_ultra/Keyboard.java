package com.limelight.remote_ultra;

import android.content.Context;
import android.graphics.Rect;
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

    private TextConnection connection;
    private KeyBar bar;
    private boolean barWanted;
    private boolean barAlone; // asked for, so it stays without the on-screen keyboard
    private boolean onScreenKeyboard;
    private boolean focused;

    Keyboard(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onCreate() {
        bar = new KeyBar(hooks.game, this, sender);
        bar.setVisibility(View.GONE);
        hooks.game.addContentView(bar, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM));
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            bar.setOnApplyWindowInsetsListener((view, insets) -> {
                onScreenKeyboardChanged(insets.isVisible(WindowInsets.Type.ime()), insets.getInsets(WindowInsets.Type.ime()).bottom);
                return insets;
            });
        }
        else {
            bar.getViewTreeObserver().addOnGlobalLayoutListener(() -> {
                final Rect visible = new Rect();
                bar.getWindowVisibleDisplayFrame(visible);
                final int covered = bar.getRootView().getHeight() - visible.bottom;
                // Less is a navigation bar
                onScreenKeyboardChanged(covered > bar.getRootView().getHeight() / 5, covered);
            });
        }
        // Clicks come from any thread
        hooks.conn.clickListener = () -> handler.post(this::finishText);
    }

    /** UI thread, before the stream ends. */
    void onPause() {
        sender.releaseAll();
    }

    void onStop() {
        sender.releaseAll();
    }

    /** On a change upstream forgets which modifiers are down. */
    void onWindowFocusChanged(boolean hasFocus) {
        sender.releaseAll();
        focused = hasFocus;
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
        final boolean show = barWanted && focused;
        if (!show) {
            sender.releaseBar();
        }
        bar.refresh(host());
        bar.setVisibility(show ? View.VISIBLE : View.GONE);
    }

    private void onScreenKeyboardChanged(boolean visible, int height) {
        final FrameLayout.LayoutParams params = (FrameLayout.LayoutParams) bar.getLayoutParams();
        final int margin = visible ? height : 0;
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
            return false;
        }

        final KeyMap.Os host = host();
        key = KeyMap.swapForHost(key, host);
        if (event.getAction() != KeyEvent.ACTION_DOWN) {
            sender.release(KeySender.DEVICE, key);
        }
        else if (event.getRepeatCount() == 0) { // the host repeats keys itself
            if (KeyMap.modifierOf(key) == 0) {
                finishText();
            }
            final int meta = event.getMetaState();
            sender.press(KeySender.DEVICE, key, flags, KeyMap.swapForHost(modifiers,
                    (meta & KeyEvent.META_CTRL_LEFT_ON) != 0, (meta & KeyEvent.META_CTRL_RIGHT_ON) != 0, host));
        }
        return true;
    }

    /** What the on-screen keyboard is told about the stream. Null, as in a plain view, when there is none. */
    public static InputConnection createInputConnection(StreamView view, EditorInfo outAttrs) {
        final Keyboard keyboard = ((Game) view.getContext()).remoteUltra.keyboard;
        if (keyboard.hooks.conn == null) {
            return null;
        }
        keyboard.connection = new TextConnection(view, keyboard, new TextMirror(keyboard.sender), outAttrs);
        return keyboard.connection;
    }

    /** True when nobody knows any more what the host's text is. */
    boolean typed(TextMirror mirror, String text, int cursor) {
        final boolean shortcut = sender.isShortcut();
        mirror.update(text, cursor, host());
        return !mirror.isEmpty() && (shortcut || text.endsWith("\n")); // Enter may have sent the message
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
            connection.restart();
        }
    }

    private KeyMap.Os host() {
        return KeyMap.hostOs(hooks.conn.remoteUltraPlatform);
    }
}
