package com.limelight.remote_ultra;

import com.limelight.Game;
import com.limelight.nvstream.NvConnection;
import com.limelight.ui.StreamView;

/** Our side of one {@link Game} screen; each part is one feature in its own file. Views reach it through their context, the Game. */
public class GameHooks {
    public final Game game;
    /** Null until {@link #onCreate}, and for good when Game has nothing to open. */
    public NvConnection conn;
    public StreamView streamView;

    public final Reconnect reconnect = new Reconnect(this);
    public final Clipboard clipboard = new Clipboard(this);
    public final Keyboard keyboard = new Keyboard(this);
    public final Gestures gestures = new Gestures(this);
    public final StreamMenu menu = new StreamMenu(this);
    private final GuestNotice guestNotice = new GuestNotice(this);
    public final GamepadNotice gamepadNotice = new GamepadNotice(this);

    public GameHooks(Game game) {
        this.game = game;
    }

    /** UI thread, before the connection starts. */
    public void onCreate(NvConnection conn, StreamView streamView) {
        this.conn = conn;
        this.streamView = streamView;
        keyboard.onCreate();
        gestures.onCreate();
        menu.onCreate();
        new CtrlAltDel(this).onCreate();
    }

    /** UI thread. May run before {@link #onCreate}. */
    public void onWindowFocusChanged(boolean hasFocus) {
        clipboard.onWindowFocusChanged(hasFocus);
        keyboard.onWindowFocusChanged();
        gestures.onWindowFocusChanged(hasFocus);
        menu.onWindowFocusChanged(hasFocus);
    }

    /** UI thread. */
    public void onPictureInPicture(boolean active) {
        if (active) {
            gestures.resetZoom(); // or the small picture shows only a corner
        }
        reconnect.onPictureInPicture(active);
        menu.onPictureInPicture(active);
    }

    /** UI thread, while the stream may still run. */
    public void onPause() {
        reconnect.onPause();
        keyboard.releaseAll();
    }

    /** UI thread: the stream runs. */
    public void onConnected() {
        reconnect.onConnected();
        clipboard.onConnected();
        menu.onConnected();
        guestNotice.onConnected();
        gamepadNotice.onConnected();
    }

    /** UI thread: the screen went away, whoever closed it. Also runs when nothing was ever connected. */
    public void onStop() {
        reconnect.onStop();
        clipboard.onStop();
        keyboard.onStop();
        gestures.onStop();
        menu.onStop();
        gamepadNotice.onStop();
    }
}
