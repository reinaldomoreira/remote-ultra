package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import com.limelight.binding.input.virtual_controller.VirtualControllerElement;

import org.junit.Test;

import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

public class PortraitGamepadTest {
    private static final int L3 = VirtualControllerElement.EID_LSB;
    private static final int R3 = VirtualControllerElement.EID_RSB;
    private static final int GUIDE = VirtualControllerElement.EID_GDB;

    // Width, height, pixels per dp. The last three: a square and half of a split screen without Android's bars, a narrow window
    private static final int[][] WINDOWS = {
            {800, 1280, 1}, {802, 802, 1}, {768, 1024, 1}, {1600, 2560, 2}, {600, 960, 1}, {802, 742, 1}, {640, 728, 1}, {400, 1280, 1}};

    private static List<Integer> upstreamIds() throws IllegalAccessException {
        List<Integer> ids = new ArrayList<>();
        for (Field field : VirtualControllerElement.class.getFields()) {
            if (field.getName().startsWith("EID_")) {
                ids.add(field.getInt(null));
            }
        }
        return ids;
    }

    private static int[] box(int upstreamId, int[] window) {
        return PortraitGamepad.box(PortraitGamepad.id(upstreamId, true, window[0], window[1]), window[0], window[1]);
    }

    private static boolean overlap(int[] a, int[] b) {
        return a[0] < b[0] + b[2] && b[0] < a[0] + a[2] && a[1] < b[1] + b[3] && b[1] < a[1] + a[3];
    }

    private static void assertFits(List<Integer> ids) {
        for (int[] window : WINDOWS) {
            List<int[]> placed = new ArrayList<>();
            // The handle of the stream menu, see remote_ultra_stream_menu.xml
            placed.add(new int[] {0, window[1] / 2 - 88 * window[2], 24 * window[2], 56 * window[2]});
            for (int id : ids) {
                int[] box = box(id, window);
                String what = id + " at " + Arrays.toString(box) + " on " + Arrays.toString(window);
                assertTrue(what, box[0] >= 0 && box[1] >= 0 && box[0] + box[2] <= window[0] && box[1] + box[3] <= window[1]);
                for (int[] other : placed) {
                    assertTrue(what + " over " + Arrays.toString(other), !overlap(box, other));
                }
                placed.add(box);
            }
        }
    }

    @Test
    public void allButtons_fitWithoutOverlap() throws IllegalAccessException {
        List<Integer> ids = upstreamIds();
        ids.removeAll(List.of(L3, R3)); // never shown with the others
        assertEquals(14, ids.size());
        assertFits(ids);
    }

    @Test
    public void onlyL3AndR3_fitWithoutOverlap() {
        assertFits(List.of(L3, R3, GUIDE));
    }

    @Test
    public void everyElementOfUpstream_hasAPlace() throws IllegalAccessException {
        for (int id : upstreamIds()) {
            assertNotNull(String.valueOf(id), box(id, WINDOWS[0]));
        }
    }

    @Test
    public void smallestTablet_hasButtonsForAThumb() throws IllegalAccessException {
        for (int id : upstreamIds()) {
            int[] box = box(id, new int[] {600, 960});
            assertTrue(id + ": " + Arrays.toString(box), Math.min(box[2], box[3]) >= 48);
        }
    }

    @Test
    public void tallScreen_keepsTheGamepadInItsLowerHalf() throws IllegalAccessException {
        for (int id : upstreamIds()) {
            assertTrue(box(id, new int[] {800, 1280})[1] >= 640);
        }
    }

    @Test
    public void landscape_keepsUpstreamsKeysAndPlaces() {
        int id = PortraitGamepad.id(L3, true, 1280, 800);
        assertEquals(L3, id);
        assertNull(PortraitGamepad.box(id, 1280, 800));
    }

    @Test
    public void nearlySquareLandscape_keepsUpstreamsKeys() {
        assertEquals(L3, PortraitGamepad.id(L3, true, 2208, 1840));
    }

    @Test
    public void phone_keepsUpstreamsKeysInAnyShape() {
        assertEquals(L3, PortraitGamepad.id(L3, false, 1080, 2400));
        assertEquals(L3, PortraitGamepad.id(L3, false, 2400, 1080));
    }

    @Test
    public void portrait_hasKeysThatUpstreamNeverUses() throws IllegalAccessException {
        List<Integer> upstream = upstreamIds();
        for (int id : upstream) {
            assertTrue(!upstream.contains(PortraitGamepad.id(id, true, 800, 1280)));
        }
    }

    @Test
    public void squareDisplay_isPortraitWithAndWithoutItsBars() {
        assertTrue(PortraitGamepad.id(L3, true, 802, 802) != L3);
        assertTrue(PortraitGamepad.id(L3, true, 802, 742) != L3);
    }

    @Test
    public void eachWindowSize_hasItsOwnKeys() throws IllegalAccessException {
        Set<Integer> keys = new HashSet<>();
        int[][] sizes = {{800, 1280}, {640, 800}, {640, 752}, {800, 1232}, {801, 1280}, {1600, 2560}};
        for (int[] size : sizes) {
            for (int id : upstreamIds()) {
                assertTrue(keys.add(PortraitGamepad.id(id, true, size[0], size[1])));
            }
        }
    }

    @Test
    public void portraitKey_staysPositiveOnA8kDisplay() {
        assertTrue(PortraitGamepad.id(GUIDE, true, 4320, 7680) > 0);
    }

    @Test
    public void lowerBar_movesTheGamepadUp() {
        int id = PortraitGamepad.id(GUIDE, true, 640, 800);
        assertEquals(PortraitGamepad.box(id, 640, 800)[1] - 48, PortraitGamepad.box(id, 640, 752)[1]);
    }
}
