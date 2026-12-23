package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class ViewportTest {
    private static final float EXACT = 0.001f;

    // 1000x500 with black bars of 100 on the left and right
    private final Viewport view = new Viewport(Viewport.MAX_SCALE);
    {
        view.layout(1200, 500, 100, 0, 1000, 500);
    }

    @Test
    public void withoutZoom_pictureIsWhereTheLayoutPutIt() {
        assertEquals(100, view.x(), EXACT);
        assertEquals(0, view.toPictureX(100), EXACT);
        assertEquals(1, view.toPictureX(1100), EXACT);
    }

    @Test
    public void zoom_keepsWhatIsUnderTheFingers() {
        float before = view.toPictureX(500);
        view.zoom(2, 500, 200, 520, 210);
        assertEquals(before, view.toPictureX(520), EXACT);
        assertEquals(0.4f, view.toPictureY(210), EXACT);
    }

    @Test
    public void zoom_usesTheBlackBars() {
        view.zoom(3, 600, 250, 600, 250);
        assertTrue(view.x() < 0);
        assertTrue(view.x() + view.width * view.scale > 1200);
    }

    @Test
    public void zoom_smallerThanTheScreen_staysCentered() {
        view.zoom(1.1f, 100, 250, 400, 250);
        assertEquals(50, view.x(), 0.01f);
    }

    @Test
    public void zoom_hasLimits() {
        view.zoom(100, 600, 250, 600, 250);
        assertEquals(Viewport.MAX_SCALE, view.scale, 0);
        view.zoom(0.001f, 600, 250, 600, 250);
        assertFalse(view.isZoomed());
        assertEquals(100, view.x(), EXACT);
    }

    @Test
    public void pan_stopsAtThePicturesEdges() {
        view.zoom(2, 600, 250, 600, 250);
        view.zoom(1, 0, 0, 5000, 5000);
        assertEquals(0, view.x(), EXACT);
        assertEquals(0, view.y(), EXACT);
        view.zoom(1, 0, 0, -5000, -5000);
        assertEquals(1200, view.x() + 2000, 0.01f);
        assertEquals(500, view.y() + 1000, 0.01f);
    }

    @Test
    public void pan_afterPushingPastAnEdge_comesBackAtOnce() {
        view.zoom(2, 600, 250, 600, 250);
        view.zoom(1, 0, 0, 5000, 0);
        view.zoom(1, 0, 0, -10, 0);
        assertEquals(-10, view.x(), 0.01f);
    }

    @Test
    public void reset_showsTheWholePicture() {
        view.zoom(3, 200, 100, 200, 100);
        view.reset();
        assertFalse(view.isZoomed());
        assertEquals(100, view.x(), EXACT);
        assertEquals(0, view.y(), EXACT);
    }

    @Test
    public void resizedWindow_keepsZoomAndMiddle() {
        view.zoom(4, 600, 250, 600, 250);
        float middle = view.toPictureX(600);
        view.layout(600, 1000, 0, 350, 600, 300);
        assertEquals(4, view.scale, 0);
        assertEquals(middle, view.toPictureX(300), EXACT);
    }

    @Test
    public void emptyLayout_isIgnored() {
        view.layout(0, 0, 0, 0, 0, 0);
        assertEquals(100, view.x(), EXACT);
    }

    @Test
    public void movedPointer_staysInView() {
        view.zoom(4, 600, 250, 600, 250);
        view.movePointer(0.45f, -0.45f);
        assertTrue(view.toPictureX(1200) > view.pointerX);
        assertTrue(view.toPictureY(0) < view.pointerY);
    }

    @Test
    public void pointer_stopsAtThePicturesEdge() {
        view.movePointer(9, -9);
        assertEquals(1, view.pointerX, 0);
        assertEquals(0, view.pointerY, 0);
    }

    @Test
    public void bringPointerIntoView_leavesViewAndVisiblePointer() {
        view.zoom(4, 600, 250, 600, 250);
        float x = view.x();
        view.pointerX = 0;
        view.bringPointerIntoView();
        assertEquals(x, view.x(), 0);
        assertTrue(view.pointerX > view.toPictureX(0));
        assertEquals(0.5f, view.pointerY, 0);
    }
}
