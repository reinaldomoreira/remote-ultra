package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

public class TouchGesturesTest implements TouchGestures.Host {
    // The picture fills the screen, and a finger moves the pointer as far as itself while slow
    private final Viewport view = new Viewport(Viewport.MAX_SCALE);
    {
        view.layout(1280, 720, 0, 0, 1280, 720);
    }
    private TouchGestures touch;
    private final List<String> sent = new ArrayList<>();
    private int movedX, movedY, scrolledX, scrolledY;
    private long now = 10_000;
    private boolean otherFingers;

    private void trackpad() {
        touch = new TouchGestures(view, this, true, 1, 1280, 720);
    }

    private void direct() {
        touch = new TouchGestures(view, this, false, 1, 1280, 720);
    }

    @Override
    public void move(int dx, int dy) {
        movedX += dx;
        movedY += dy;
    }

    @Override
    public void position(float x, float y) {
        sent.add("at " + Math.round(x * 1280) + "," + Math.round(y * 720));
    }

    @Override
    public void button(byte button, boolean down) {
        sent.add((button == 1 ? "left " : "right ") + (down ? "down" : "up"));
    }

    @Override
    public void scroll(int horizontal, int vertical) {
        scrolledX += horizontal;
        scrolledY += vertical;
    }

    @Override
    public void toggleKeyboard() {
        sent.add("keyboard");
    }

    private void expect(String... events) {
        assertEquals(Arrays.asList(events), sent);
        sent.clear();
    }

    /** Time passes, with the timer the app sets. */
    private void pass(int ms) {
        long end = now + ms;
        while (touch.nextTick() <= end) {
            now = Math.max(now, touch.nextTick());
            touch.tick(now);
        }
        now = end;
    }

    private void down(int id, float x, float y) {
        if (id == 0 && !otherFingers) touch.firstDown(id, x, y, now); else touch.down(id, x, y, now);
    }

    private void up(int id) {
        touch.up(id, now);
    }

    /** Each finger as id, x, y. */
    private void move(int ms, float... fingers) {
        pass(ms);
        for (int i = 0; i < fingers.length; i += 3) {
            touch.move((int) fingers[i], fingers[i + 1], fingers[i + 2]);
        }
        touch.moved(now);
    }

    private void tap() {
        down(0, 100, 100);
        pass(50);
        up(0);
    }

    private void zoomIn() {
        view.zoom(2, 640, 360, 640, 360);
    }

    // Trackpad

    @Test
    public void trackpad_tap_clicksOnce() {
        trackpad();
        tap();
        expect("left down");
        pass(1000);
        expect("left up");
        assertEquals(TouchGestures.NEVER, touch.nextTick());
    }

    @Test
    public void trackpad_tapWithATremble_stillClicks() {
        trackpad();
        down(0, 100, 100);
        move(20, 0, 104, 103);
        pass(20);
        up(0);
        expect("left down");
        assertEquals(0, movedX);
    }

    @Test
    public void trackpad_slowTap_doesNothing() {
        trackpad();
        down(0, 100, 100);
        pass(TouchGestures.TAP_TIME);
        up(0);
        pass(1000);
        expect();
    }

    @Test
    public void trackpad_doubleTap_clicksTwiceWithAGap() {
        trackpad();
        tap();
        pass(100);
        tap();
        expect("left down", "left up");
        pass(TouchGestures.BETWEEN_CLICKS_TIME - 1);
        expect();
        pass(1);
        expect("left down");
        pass(1000);
        expect("left up");
    }

    @Test
    public void trackpad_tapsFarApart_areSeparateClicks() {
        trackpad();
        tap();
        pass(TouchGestures.DOUBLE_TAP_TIME);
        expect("left down", "left up");
        tap();
        expect("left down");
    }

    @Test
    public void trackpad_doubleTapAndHold_dragsUntilTheFingerLifts() {
        trackpad();
        tap();
        pass(100);
        down(0, 100, 100);
        move(20, 0, 120, 100);
        move(1000, 0, 150, 100);
        expect("left down");
        assertEquals(30, movedX);
        up(0);
        expect("left up");
    }

    @Test
    public void trackpad_doubleTapAndHoldStill_keepsTheButton() {
        trackpad();
        tap();
        pass(100);
        down(0, 100, 100);
        pass(5000);
        expect("left down");
        up(0);
        pass(1000);
        expect("left up");
    }

    @Test
    public void trackpad_anotherFingerDuringADrag_changesNothing() {
        trackpad();
        tap();
        down(0, 100, 100);
        move(20, 0, 120, 100);
        down(1, 500, 500);
        move(1000, 0, 130, 100, 1, 600, 600);
        up(1);
        move(1000, 0, 140, 100);
        expect("left down");
        assertEquals(20, movedX);
        assertEquals(0, movedY);
        up(0);
        expect("left up");
    }

    @Test
    public void trackpad_move_sendsNoClick() {
        trackpad();
        down(0, 100, 100);
        move(20, 0, 120, 100);
        move(1000, 0, 130, 90);
        up(0);
        pass(1000);
        expect();
        assertEquals(10, movedX);
        assertEquals(-10, movedY);
    }

    @Test
    public void trackpad_restingFinger_movesByTheSmallestStep() {
        trackpad();
        down(0, 100, 100);
        pass(TouchGestures.TAP_TIME);
        move(100, 0, 101, 100);
        assertEquals(1, movedX);
    }

    @Test
    public void trackpad_fastMove_goesFarther() {
        trackpad();
        down(0, 100, 100);
        move(20, 0, 120, 100);
        move(10, 0, 160, 100);
        assertEquals(120, movedX);
    }

    @Test
    public void trackpad_slowMove_losesNoFractions() {
        view.layout(2560, 1440, 0, 0, 2560, 1440);
        trackpad();
        down(0, 100, 100);
        pass(TouchGestures.TAP_TIME);
        for (int i = 1; i <= 10; i++) {
            move(100, 0, 100 + i, 100);
        }
        assertEquals(5, movedX);
    }

    @Test
    public void trackpad_twoFingerTap_rightClicks() {
        trackpad();
        down(0, 100, 100);
        pass(30);
        down(1, 200, 100);
        pass(60);
        up(0);
        pass(10);
        up(1);
        expect("right down");
        pass(1000);
        expect("right up");
    }

    @Test
    public void trackpad_slowTwoFingerTap_doesNothing() {
        trackpad();
        down(0, 100, 100);
        down(1, 200, 100);
        pass(TouchGestures.TAP_TIME);
        up(0);
        up(1);
        expect();
    }

    @Test
    public void trackpad_twoFingers_scrollWithTheContent() {
        trackpad();
        down(0, 100, 100);
        down(1, 200, 100);
        move(20, 0, 100, 120, 1, 200, 120);
        move(20, 0, 110, 150, 1, 210, 150);
        assertEquals(-50, scrolledX);
        assertEquals(150, scrolledY);
        up(0);
        up(1);
        pass(1000);
        expect();
        assertFalse(view.isZoomed());
    }

    @Test
    public void trackpad_fingerLeftAfterAScroll_doesNotMoveThePointer() {
        trackpad();
        down(0, 100, 100);
        down(1, 200, 100);
        move(20, 0, 100, 120, 1, 200, 120);
        up(1);
        move(20, 0, 300, 300);
        up(0);
        expect();
        assertEquals(0, movedX);
        assertEquals(0, scrolledY);
    }

    @Test
    public void trackpad_secondFingerDuringAMove_scrolls() {
        trackpad();
        down(0, 100, 100);
        move(20, 0, 120, 100);
        down(1, 220, 100);
        move(20, 0, 120, 120, 1, 220, 120);
        move(20, 0, 120, 130, 1, 220, 130);
        assertEquals(50, scrolledY);
    }

    @Test
    public void trackpad_secondFingerTapDuringAMove_isNoClick() {
        trackpad();
        down(0, 100, 100);
        move(20, 0, 120, 100);
        down(1, 220, 100);
        up(1);
        up(0);
        expect();
    }

    @Test
    public void trackpad_scrollRightAfterATap_releasesTheButtonFirst() {
        trackpad();
        tap();
        pass(50);
        down(0, 100, 100);
        down(1, 200, 100);
        expect("left down", "left up");
        move(20, 0, 100, 120, 1, 200, 120);
        move(20, 0, 100, 130, 1, 200, 130);
        assertEquals(50, scrolledY);
    }

    @Test
    public void trackpad_pinch_zoomsAndNeverScrolls() {
        trackpad();
        down(0, 600, 360);
        down(1, 700, 360);
        move(20, 0, 580, 360, 1, 720, 360);
        move(20, 0, 510, 360, 1, 790, 360);
        assertEquals(2, view.scale, 0.001f);
        assertEquals(0, scrolledX);
        up(0);
        up(1);
        pass(1000);
        expect("at 640,360");
    }

    @Test
    public void trackpad_pinchAroundAStillFinger_zooms() {
        trackpad();
        down(0, 600, 360);
        down(1, 700, 360);
        move(20, 0, 600, 360, 1, 720, 360);
        move(20, 0, 600, 360, 1, 840, 360);
        assertEquals(2, view.scale, 0.001f);
    }

    @Test
    public void trackpad_pinchAwayFromThePointer_bringsItIntoView() {
        trackpad();
        down(0, 100, 100);
        down(1, 200, 100);
        move(20, 0, 80, 100, 1, 220, 100);
        move(20, 0, 10, 100, 1, 290, 100);
        move(20, 0, 10, 100, 1, 570, 100);
        up(0);
        assertEquals(1, sent.size());
        assertTrue(view.pointerX < view.toPictureX(1280));
        assertTrue(view.pointerX > view.toPictureX(0));
    }

    @Test
    public void trackpad_zoomed_viewFollowsThePointer() {
        trackpad();
        zoomIn();
        down(0, 100, 100);
        pass(TouchGestures.TAP_TIME);
        for (int i = 1; i <= 50; i++) {
            move(100, 0, 100 + 10 * i, 100);
        }
        // 500 pixels on the screen, half as many on the picture
        assertEquals("at 890,360", sent.get(sent.size() - 1));
        assertEquals(0, movedX);
        assertTrue(view.x() < -640);
        assertTrue(view.pointerX < view.toPictureX(1280));
    }

    @Test
    public void trackpad_zoomedAcrossThePicture_stopsAtItsEdge() {
        trackpad();
        zoomIn();
        down(0, 0, 100);
        pass(TouchGestures.TAP_TIME);
        for (int i = 1; i <= 40; i++) {
            move(10, 0, 100 * i, 100);
        }
        assertEquals("at 1280,360", sent.get(sent.size() - 1));
        assertEquals(-1280, view.x(), 0.01f);
    }

    // Direct touch

    @Test
    public void direct_tap_clicksThere() {
        direct();
        tap();
        expect("at 100,100", "left down");
        pass(TouchGestures.CLICK_TIME);
        expect("left up");
    }

    @Test
    public void direct_slowTap_stillClicks() {
        direct();
        down(0, 100, 100);
        pass(TouchGestures.LONG_PRESS_TIME - 1);
        up(0);
        expect("at 100,100", "left down");
    }

    @Test
    public void direct_zoomedTap_clicksWhatIsUnderTheFinger() {
        direct();
        zoomIn();
        tap();
        expect("at 370,230", "left down");
    }

    @Test
    public void direct_tapBesideThePicture_clicksItsEdge() {
        view.layout(1280, 720, 160, 0, 960, 720);
        direct();
        tap();
        expect("at 0,100", "left down");
    }

    @Test
    public void direct_doubleTap_clicksTheSamePlaceTwice() {
        direct();
        tap();
        pass(120);
        down(0, 110, 105);
        pass(50);
        up(0);
        expect("at 100,100", "left down", "left up", "left down");
    }

    @Test
    public void direct_twoTapsInTwoPlaces_clickBoth() {
        direct();
        tap();
        pass(120);
        down(0, 200, 100);
        pass(50);
        up(0);
        expect("at 100,100", "left down", "left up", "at 200,100", "left down");
    }

    @Test
    public void direct_longPress_rightClicksOnce() {
        direct();
        down(0, 100, 100);
        pass(TouchGestures.LONG_PRESS_TIME);
        expect("at 100,100", "right down");
        pass(1000);
        expect("right up");
        move(20, 0, 300, 300);
        up(0);
        expect();
    }

    @Test
    public void direct_movingFinger_drags() {
        direct();
        down(0, 100, 100);
        move(20, 0, 120, 100);
        expect("at 100,100", "left down", "at 120,100");
        move(1000, 0, 200, 150);
        up(0);
        expect("at 200,150", "left up");
    }

    @Test
    public void direct_secondFingerDuringADrag_dropsAndScrolls() {
        direct();
        down(0, 100, 100);
        move(20, 0, 120, 100);
        down(1, 220, 100);
        expect("at 100,100", "left down", "at 120,100", "left up");
        move(20, 0, 120, 120, 1, 220, 120);
        move(20, 0, 120, 130, 1, 220, 130);
        expect("at 170,100");
        assertEquals(50, scrolledY);
    }

    @Test
    public void direct_twoFingersZoomed_panInsteadOfScrolling() {
        direct();
        zoomIn();
        down(0, 100, 100);
        down(1, 200, 100);
        move(20, 0, 120, 100, 1, 220, 100);
        move(20, 0, 150, 90, 1, 250, 90);
        assertEquals(-610, view.x(), 0.01f);
        assertEquals(-370, view.y(), 0.01f);
        assertEquals(0, scrolledX);
        expect();
    }

    @Test
    public void direct_pinch_zoomsWithoutInput() {
        direct();
        down(0, 600, 360);
        down(1, 700, 360);
        move(20, 0, 580, 360, 1, 720, 360);
        move(20, 0, 510, 360, 1, 790, 360);
        up(0);
        up(1);
        assertEquals(2, view.scale, 0.001f);
        pass(1000);
        expect();
    }

    @Test
    public void direct_twoFingerTap_doesNothing() {
        direct();
        down(0, 100, 100);
        down(1, 200, 100);
        up(0);
        up(1);
        pass(1000);
        expect();
    }

    // Both

    @Test
    public void threeFingerTap_togglesTheKeyboard() {
        for (boolean trackpad : new boolean[] { true, false }) {
            if (trackpad) trackpad(); else direct();
            down(0, 100, 100);
            pass(20);
            down(1, 200, 100);
            pass(20);
            down(2, 300, 100);
            pass(50);
            up(1);
            up(0);
            up(2);
            pass(1000);
            expect("keyboard");
        }
    }

    @Test
    public void thirdFingerDuringAScroll_endsItWithoutAKeyboard() {
        trackpad();
        down(0, 100, 100);
        down(1, 200, 100);
        move(20, 0, 100, 120, 1, 200, 120);
        down(2, 300, 100);
        move(20, 0, 100, 200, 1, 200, 200);
        up(2);
        up(1);
        up(0);
        expect();
        assertEquals(0, scrolledY);
    }

    @Test
    public void threeFingersThatMove_doNothing() {
        trackpad();
        down(0, 100, 100);
        down(1, 200, 100);
        down(2, 300, 100);
        move(20, 0, 100, 150, 1, 200, 150, 2, 300, 150);
        up(0);
        up(1);
        up(2);
        expect();
    }

    @Test
    public void fourFingerTap_doesNothing() {
        trackpad();
        for (int id = 0; id < 4; id++) down(id, 100 * id, 100);
        for (int id = 0; id < 4; id++) up(id);
        expect();
    }

    @Test
    public void fingerThatTapsBesideARestingOne_isNoTapOfTwo() {
        trackpad();
        down(0, 100, 100);
        down(1, 200, 100);
        up(1);
        down(1, 200, 100);
        up(1);
        up(0);
        expect();
    }

    @Test
    public void cancel_releasesADrag() {
        for (boolean trackpad : new boolean[] { true, false }) {
            if (trackpad) {
                trackpad();
                tap();
            }
            else {
                direct();
            }
            down(0, 100, 100);
            move(20, 0, 150, 100);
            sent.clear();
            touch.cancel();
            expect("left up");
            move(20, 0, 300, 300);
            up(0);
            pass(5000);
            expect();
            assertEquals(TouchGestures.NEVER, touch.nextTick());
        }
    }

    @Test
    public void cancel_ignoresNewFingersUntilTheScreenWasEmpty() {
        direct();
        down(0, 100, 100);
        touch.cancel();
        otherFingers = true;
        down(1, 200, 100);
        move(20, 1, 300, 100);
        up(1);
        up(0);
        expect();
        otherFingers = false;
        tap();
        expect("at 100,100", "left down");
    }

    @Test
    public void cancelledPalm_doesNotDropTheDrag() {
        trackpad();
        tap();
        down(0, 100, 100);
        move(20, 0, 120, 100);
        down(1, 500, 500);
        touch.cancelFinger(1, now);
        move(1000, 0, 130, 100);
        expect("left down");
        assertEquals(10, movedX);
        touch.cancelFinger(0, now);
        expect("left up");
    }

    @Test
    public void cancelledFingerAfterATap_releasesTheButton() {
        trackpad();
        tap();
        down(0, 100, 100);
        touch.cancelFinger(0, now);
        pass(1000);
        expect("left down", "left up");
    }

    @Test
    public void cancelledFinger_isNoTap() {
        trackpad();
        down(0, 100, 100);
        touch.cancelFinger(0, now);
        pass(1000);
        expect();
    }

    @Test
    public void pinchBackToAlmostNothing_scrollsAgain() {
        direct();
        view.zoom(1.04f, 640, 360, 640, 360);
        down(0, 600, 360);
        down(1, 700, 360);
        move(20, 0, 580, 360, 1, 720, 360);
        up(0);
        up(1);
        assertFalse(view.isZoomed());
    }

    @Test
    public void cancelledPinch_bringsThePointerIntoView() {
        trackpad();
        view.pointerX = 0;
        zoomIn();
        down(0, 600, 360);
        down(1, 700, 360);
        move(20, 0, 580, 360, 1, 720, 360);
        touch.cancel();
        assertEquals(1, sent.size());
        assertTrue(view.pointerX > view.toPictureX(0));
    }

    @Test
    public void cancel_releasesAClick() {
        trackpad();
        tap();
        touch.cancel();
        pass(1000);
        expect("left down", "left up");
    }

    @Test
    public void cancel_betweenTheClicksOfADoubleClick_dropsTheSecond() {
        trackpad();
        tap();
        tap();
        touch.cancel();
        pass(1000);
        expect("left down", "left up");
    }

    @Test
    public void firstFinger_whenAnotherNeverLifted_startsClean() {
        direct();
        down(0, 100, 100);
        move(20, 0, 150, 100);
        sent.clear();
        touch.firstDown(0, 300, 300, now);
        expect("left up");
        up(0);
        expect("at 300,300", "left down");
    }

    @Test
    public void lateTimer_stillReleasesBeforeTheNextTouch() {
        trackpad();
        tap();
        now += 5000; // nobody called tick
        down(0, 100, 100);
        expect("left down", "left up");
    }
}
