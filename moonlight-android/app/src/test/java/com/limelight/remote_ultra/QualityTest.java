package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class QualityTest {
    private final Quality quality = new Quality();

    @Test
    public void fewLostPictures_areGood() {
        quality.onSecond(3, 60);
        assertTrue(quality.isGood());
    }

    @Test
    public void manyLostPictures_areReduced() {
        quality.onSecond(4, 60);
        assertFalse(quality.isGood());
    }

    @Test
    public void fewPicturesWithoutLoss_areGood() {
        quality.onSecond(0, 2);
        assertTrue(quality.isGood());
    }

    @Test
    public void silence_isReduced() {
        quality.onSilence();
        assertFalse(quality.isGood());
    }

    @Test
    public void afterLosses_isGoodOnlyOnceTheyStayAway() {
        quality.onSecond(30, 60);
        for (int i = 1; i < Quality.CLEAN_SECONDS; i++) {
            quality.onSecond(0, 60);
            assertFalse(quality.isGood());
        }
        quality.onSecond(0, 60);
        assertTrue(quality.isGood());
    }

    @Test
    public void resolution_isNamedByItsLines() {
        assertEquals("1080p", Quality.resolution(1920, 1080));
        assertEquals("1080p", Quality.resolution(1080, 1920));
        assertEquals("4K", Quality.resolution(3840, 2160));
    }
}
