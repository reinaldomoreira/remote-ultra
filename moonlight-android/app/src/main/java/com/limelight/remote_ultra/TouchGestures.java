package com.limelight.remote_ultra;

import com.limelight.nvstream.input.MouseButtonPacket;

import java.util.LinkedHashMap;
import java.util.Map;

/** Turns fingers into mouse input and zoom. Knows no Android: times are in ms and come in, positions are in pixels of the view's container. */
class TouchGestures {
    interface Host {
        /** In pixels of the stream. */
        void move(int dx, int dy);

        /** From 0 to 1 on the picture. */
        void position(float x, float y);

        void button(byte button, boolean down);

        /** 120 is one notch; up and right are positive. */
        void scroll(int horizontal, int vertical);

        void showKeyboard();
    }

    static final long NEVER = Long.MAX_VALUE;

    static final int TAP_TIME = 300;
    static final int LONG_PRESS_TIME = 650;
    /** From a tap to the finger's return that makes it a double tap or a drag. */
    static final int DOUBLE_TAP_TIME = 250;
    /** Programs that ask for the state of the buttons now and then miss a shorter click. */
    static final int CLICK_TIME = 100;
    /** The host holds back a release by 10 ms, and drops it when the next press comes sooner. */
    static final int BETWEEN_CLICKS_TIME = 30;

    private static final float SLOP_DP = 8;
    private static final float DOUBLE_TAP_DP = 24;
    private static final int SCROLL_SPEED = 5;
    private static final int REFERENCE_HEIGHT = 720; // upstream's: a finger moves the same share of any screen

    private static final byte NONE = 0;
    private static final byte LEFT = MouseButtonPacket.BUTTON_LEFT;
    private static final byte RIGHT = MouseButtonPacket.BUTTON_RIGHT;

    private enum State {
        /** No finger, or only some whose gesture is over. */
        OVER,
        /** One finger that may become anything. */
        ONE,
        /** The same just after a tap, whose button is still down. */
        AFTER_TAP,
        MOVE, DRAG,
        /** Several fingers that may tap, two of them also scroll or pinch. */
        SEVERAL,
        SCROLL, PINCH
    }

    private static class Finger {
        float x, y;
    }

    private final Viewport view;
    private final Host host;
    private final boolean trackpad;
    float density; // of the display the picture is on
    private final int streamWidth, streamHeight;

    private final Map<Integer, Finger> fingers = new LinkedHashMap<>();
    private State state = State.OVER;
    private long lastDownTime, lastMoveTime;
    /** How many fingers were down at the last touch. */
    private int touches;
    private boolean mayTap;
    /** After a cancel, until the screen was empty: the next finger would pass for the first. */
    private boolean ignoring;
    private int dragFinger;
    /** The middle of the fingers and the distance between two, at the last touch or already handled. */
    private float x, y, span;
    private float restX, restY;

    private byte held = NONE;
    private long pressTime = NEVER, releaseTime = NEVER;
    private long lastClickTime;
    private float lastClickX, lastClickY;
    private boolean clicked;

    TouchGestures(Viewport view, Host host, boolean trackpad, float density, int streamWidth, int streamHeight) {
        this.view = view;
        this.host = host;
        this.trackpad = trackpad;
        this.density = density;
        this.streamWidth = streamWidth;
        this.streamHeight = streamHeight;
    }

    /** The first finger on an empty screen. A finger we still know of left without a word. */
    void firstDown(int id, float x, float y, long time) {
        if (!fingers.isEmpty()) {
            cancel();
        }
        ignoring = false;
        down(id, x, y, time);
    }

    void down(int id, float x, float y, long time) {
        if (ignoring) {
            return;
        }
        tick(time);
        boolean first = fingers.isEmpty();
        // A finger that comes back while another stayed is no tap
        mayTap = first || mayTap && fingers.size() == touches;
        finger(id, x, y);
        touches = fingers.size();
        lastDownTime = time;

        if (first) {
            if (pressTime != NEVER) {
                pressTime = NEVER;
                press(LEFT, NEVER);
            }
            dragFinger = id;
            if (trackpad && held == LEFT) {
                releaseTime = NEVER;
                state = State.AFTER_TAP;
            }
            else {
                release();
                state = State.ONE;
            }
        }
        else if (state == State.DRAG && trackpad) {
            return; // a hand that rests on the screen must not drop what it drags
        }
        else {
            release();
            endPinch();
            if (state != State.ONE && state != State.AFTER_TAP && state != State.SEVERAL) {
                mayTap = false;
            }
            state = touches == 2 || mayTap && touches == 3 ? State.SEVERAL : State.OVER;
        }
        measure(time);
    }

    private void finger(int id, float x, float y) {
        Finger finger = new Finger();
        finger.x = x;
        finger.y = y;
        fingers.put(id, finger);
    }

    /** One of the fingers of an event; {@link #moved} follows. */
    void move(int id, float x, float y) {
        if (fingers.containsKey(id)) {
            finger(id, x, y);
        }
    }

    void moved(long time) {
        tick(time);
        if (state == State.OVER || fingers.size() < touches && state != State.DRAG) {
            return;
        }
        float oldX = x, oldY = y, oldSpan = span;
        long elapsed = time - lastMoveTime;
        measure(time);
        float dx = x - oldX, dy = y - oldY;
        float slop = SLOP_DP * density;

        switch (state) {
            case ONE:
            case AFTER_TAP:
                if (Math.hypot(dx, dy) < slop) {
                    keepWaiting(oldX, oldY, oldSpan);
                    break;
                }
                mayTap = false;
                if (state == State.AFTER_TAP) {
                    state = State.DRAG;
                }
                else if (trackpad) {
                    state = State.MOVE;
                }
                else {
                    state = State.DRAG;
                    positionForClick(oldX, oldY);
                    press(LEFT, NEVER);
                    position(x, y);
                }
                break;

            case MOVE:
            case DRAG:
                if (trackpad) {
                    movePointer(dx, dy, elapsed);
                }
                else {
                    position(x, y);
                }
                break;

            case SEVERAL:
                float spread = Math.abs(span - oldSpan), distance = (float) Math.hypot(dx, dy);
                if (distance < slop && spread < 2 * slop) {
                    keepWaiting(oldX, oldY, oldSpan);
                    break;
                }
                mayTap = false;
                if (touches != 2) {
                    state = State.OVER;
                }
                else if (spread > distance) {
                    state = State.PINCH;
                }
                else {
                    state = State.SCROLL;
                    if (!trackpad && !view.isZoomed()) {
                        position(oldX, oldY); // scrolls what is under the fingers
                    }
                }
                break;

            case SCROLL:
                if (!trackpad && view.isZoomed()) {
                    view.zoom(1, oldX, oldY, x, y);
                }
                else {
                    scroll(dx, dy);
                }
                break;

            case PINCH:
                // Fingers that touch have no distance to grow from
                view.zoom(Math.max(span, slop) / Math.max(oldSpan, slop), oldX, oldY, x, y);
                break;

            default:
                break;
        }
    }

    void up(int id, long time) {
        tick(time);
        if (fingers.remove(id) == null) {
            return;
        }
        if (state == State.DRAG) {
            if (id == dragFinger) {
                release();
                state = State.OVER;
            }
        }
        else if (state != State.SEVERAL && !fingers.isEmpty()) {
            endPinch();
            state = State.OVER;
        }
        if (fingers.isEmpty()) {
            if (mayTap) {
                tap(time);
            }
            else if (state == State.AFTER_TAP) {
                release();
            }
            state = State.OVER;
        }
    }

    private void tap(long time) {
        if (state == State.AFTER_TAP) {
            release();
            pressTime = time + BETWEEN_CLICKS_TIME;
        }
        else if (state == State.ONE && trackpad) {
            press(LEFT, time + DOUBLE_TAP_TIME);
        }
        else if (state == State.ONE) {
            positionForClick(x, y);
            press(LEFT, time + CLICK_TIME);
            clicked = true;
            lastClickTime = time;
            lastClickX = x;
            lastClickY = y;
        }
        else if (state == State.SEVERAL && time - lastDownTime < TAP_TIME) {
            if (touches == 3) {
                host.showKeyboard();
            }
            else if (trackpad) {
                press(RIGHT, time + CLICK_TIME);
            }
        }
    }

    /** Android takes one finger back, such as the palm of a hand. */
    void cancelFinger(int id, long time) {
        mayTap = false;
        up(id, time);
    }

    /** Forgets the fingers and lets go of the button. */
    void cancel() {
        endPinch();
        fingers.clear();
        ignoring = true;
        state = State.OVER;
        pressTime = NEVER;
        release();
    }

    /** When {@link #tick} has something to do, if no finger does anything before. */
    long nextTick() {
        long next = Math.min(pressTime, releaseTime);
        if (state == State.AFTER_TAP || state == State.ONE) {
            next = Math.min(next, lastDownTime + (trackpad ? TAP_TIME : LONG_PRESS_TIME));
        }
        return next;
    }

    void tick(long time) {
        if (time >= pressTime) {
            pressTime = NEVER;
            press(LEFT, time + DOUBLE_TAP_TIME);
        }
        if (time >= releaseTime) {
            release();
        }
        if (state == State.AFTER_TAP && time >= lastDownTime + TAP_TIME) {
            mayTap = false;
            state = State.DRAG;
        }
        else if (state == State.ONE && trackpad && time >= lastDownTime + TAP_TIME) {
            mayTap = false;
            state = State.MOVE; // no tap any more, so even the smallest move counts
        }
        else if (state == State.ONE && !trackpad && time >= lastDownTime + LONG_PRESS_TIME) {
            mayTap = false;
            state = State.OVER;
            position(x, y);
            press(RIGHT, time + CLICK_TIME);
        }
    }

    private void press(byte button, long until) {
        release();
        held = button;
        releaseTime = until;
        host.button(button, true);
    }

    private void release() {
        releaseTime = NEVER;
        if (held != NONE) {
            host.button(held, false);
            held = NONE;
        }
    }

    /** The second click of a double click lands where the first did, or the host sees two clicks. */
    private void positionForClick(float x, float y) {
        if (!clicked || lastDownTime - lastClickTime > DOUBLE_TAP_TIME
                || Math.hypot(x - lastClickX, y - lastClickY) > DOUBLE_TAP_DP * density) {
            position(x, y);
        }
    }

    private void position(float x, float y) {
        view.pointerX = Viewport.clamp(view.toPictureX(x), 0, 1);
        view.pointerY = Viewport.clamp(view.toPictureY(y), 0, 1);
        host.position(view.pointerX, view.pointerY);
    }

    private void movePointer(float dx, float dy, long elapsed) {
        float speed = (float) Math.hypot(dx, dy) / density / Math.max(elapsed, 4); // some screens report faster than their clock counts
        float gain = Viewport.clamp(1 + (speed - 0.3f) * 1.7f, 1, 3);
        if (view.isZoomed()) {
            // The host may accelerate relative moves; only absolute ones tell the view where the pointer is
            view.movePointer(dx * gain / (view.width * view.scale), dy * gain / (view.height * view.scale));
            host.position(view.pointerX, view.pointerY);
            return;
        }
        restX += dx * gain * reference();
        restY += dy * gain * reference();
        int moveX = (int) restX, moveY = (int) restY;
        restX -= moveX;
        restY -= moveY;
        if (moveX != 0 || moveY != 0) {
            view.movePointer((float) moveX / streamWidth, (float) moveY / streamHeight);
            host.move(moveX, moveY);
        }
    }

    private void scroll(float dx, float dy) {
        restX -= dx * reference() * SCROLL_SPEED; // the content follows the fingers
        restY += dy * reference() * SCROLL_SPEED;
        int horizontal = (int) restX, vertical = (int) restY;
        restX -= horizontal;
        restY -= vertical;
        if (horizontal != 0 || vertical != 0) {
            host.scroll(horizontal, vertical);
        }
    }

    private float reference() {
        return REFERENCE_HEIGHT / Math.min(view.width, view.height);
    }

    private void endPinch() {
        if (state != State.PINCH) {
            return;
        }
        if (view.scale < 1.05f) {
            view.reset(); // looks like no zoom, but would still pan instead of scroll
        }
        if (trackpad && view.isZoomed()) {
            view.bringPointerIntoView();
            host.position(view.pointerX, view.pointerY);
        }
    }

    private void measure(long time) {
        lastMoveTime = time;
        if (state == State.DRAG) {
            Finger finger = fingers.get(dragFinger);
            x = finger.x;
            y = finger.y;
            return;
        }
        float sumX = 0, sumY = 0;
        Finger last = null;
        for (Finger finger : fingers.values()) {
            sumX += finger.x;
            sumY += finger.y;
            if (last != null) {
                span = (float) Math.hypot(finger.x - last.x, finger.y - last.y);
            }
            last = finger;
        }
        x = sumX / fingers.size();
        y = sumY / fingers.size();
    }

    private void keepWaiting(float x, float y, float span) {
        this.x = x;
        this.y = y;
        this.span = span;
    }
}
