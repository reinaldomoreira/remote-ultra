package com.limelight.remote_ultra;

import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;

import com.limelight.R;
import com.limelight.preferences.PreferenceConfiguration;

/** Finger gestures and the local zoom of the picture. */
public class Gestures implements TouchGestures.Host {
    private final GameHooks hooks;
    private final Handler handler = new Handler(Looper.getMainLooper());
    // Before Android 7 the picture of a SurfaceView does not scale with the view
    private final Viewport view = new Viewport(Build.VERSION.SDK_INT >= Build.VERSION_CODES.N ? Viewport.MAX_SCALE : 1);
    /** Null while fingers are upstream's: before the start, and with the gamepad on the screen, for games. */
    private TouchGestures touch;
    private boolean absoluteMouse;
    private int streamWidth, streamHeight;

    private final Runnable tick = () -> {
        touch.tick(SystemClock.uptimeMillis());
        update();
    };

    Gestures(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onCreate() {
        hooks.menu.add(() -> isZoomed() ? new StreamMenu.Entry(hooks.game.getString(R.string.remote_ultra_reset_zoom), this::resetZoom) : null);
        PreferenceConfiguration prefs = PreferenceConfiguration.readPreferences(hooks.game);
        if (prefs.onscreenController) {
            return;
        }
        absoluteMouse = prefs.absoluteMouseMode;
        streamWidth = prefs.width;
        streamHeight = prefs.height;
        touch = new TouchGestures(view, this, prefs.touchscreenTrackpad,
                hooks.game.getResources().getDisplayMetrics().density, streamWidth, streamHeight);
        hooks.streamView.addOnLayoutChangeListener((v, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) -> {
            View container = (View) v.getParent();
            view.layout(container.getWidth(), container.getHeight(), left, top, right - left, bottom - top);
            update();
        });
    }

    void onWindowFocusChanged(boolean hasFocus) {
        if (!hasFocus) {
            cancel();
        }
    }

    void onStop() {
        cancel();
    }

    /** Lets go of the mouse button; the fingers on the screen do nothing more. UI thread. */
    public void cancel() {
        if (touch != null) {
            touch.cancel();
            update();
        }
    }

    /** Whether {@link #resetZoom} would change anything. */
    public boolean isZoomed() {
        return view.isZoomed();
    }

    /** Shows the whole picture again. UI thread. */
    public void resetZoom() {
        view.reset();
        if (touch != null) {
            update();
        }
    }

    /** Fingers only, no mouse or pen; also their hover events, for which the view may be null. True: upstream's touch handling does not see the event. */
    public boolean onTouch(View source, MotionEvent event) {
        if (touch == null) {
            return false;
        }
        int index = event.getActionIndex(), id = event.getPointerId(index);
        long time = event.getEventTime();
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                touch.density = hooks.game.getResources().getDisplayMetrics().density; // the stream may have changed display
                touch.firstDown(id, event.getX(), event.getY(), time);
                break;
            case MotionEvent.ACTION_POINTER_DOWN:
                touch.down(id, event.getX(index), event.getY(index), time);
                break;
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < event.getPointerCount(); i++) {
                    touch.move(event.getPointerId(i), event.getX(i), event.getY(i));
                }
                touch.moved(time);
                break;
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_UP:
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU && (event.getFlags() & MotionEvent.FLAG_CANCELED) != 0) {
                    touch.cancelFinger(id, time);
                }
                else {
                    touch.up(id, time);
                }
                break;
            case MotionEvent.ACTION_CANCEL:
                touch.cancel();
                break;
            default:
                return false;
        }
        update();
        return true;
    }

    /** From the background's coordinates to the picture's; Android itself maps events on the picture. */
    public float toStreamX(float x) {
        return (x - hooks.streamView.getX()) / hooks.streamView.getScaleX();
    }

    public float toStreamY(float y) {
        return (y - hooks.streamView.getY()) / hooks.streamView.getScaleY();
    }

    private void update() {
        handler.removeCallbacks(tick);
        if (touch.nextTick() != TouchGestures.NEVER) {
            handler.postAtTime(tick, touch.nextTick());
        }
        View picture = hooks.streamView;
        picture.setPivotX(0);
        picture.setPivotY(0);
        picture.setScaleX(view.scale);
        picture.setScaleY(view.scale);
        // Without zoom the layout places the picture, on whole pixels
        picture.setTranslationX(view.isZoomed() ? view.x() - picture.getLeft() : 0);
        picture.setTranslationY(view.isZoomed() ? view.y() - picture.getTop() : 0);
    }

    @Override
    public void move(int dx, int dy) {
        if (absoluteMouse) {
            hooks.conn.sendMouseMoveAsMousePosition((short) dx, (short) dy, (short) streamWidth, (short) streamHeight);
        }
        else {
            hooks.conn.sendMouseMove((short) dx, (short) dy);
        }
    }

    @Override
    public void position(float x, float y) {
        // Finer than the screen's pixels, for a zoomed picture
        hooks.conn.sendMousePosition((short) (x * Short.MAX_VALUE), (short) (y * Short.MAX_VALUE), Short.MAX_VALUE, Short.MAX_VALUE);
    }

    @Override
    public void button(byte button, boolean down) {
        if (down) {
            hooks.conn.sendMouseButtonDown(button);
        }
        else {
            hooks.conn.sendMouseButtonUp(button);
        }
    }

    @Override
    public void scroll(int horizontal, int vertical) {
        if (vertical != 0) {
            hooks.conn.sendMouseHighResScroll((short) vertical);
        }
        if (horizontal != 0) {
            hooks.conn.sendMouseHighResHScroll((short) horizontal);
        }
    }

    @Override
    public void showKeyboard() {
        hooks.keyboard.showKeyboard();
    }
}
