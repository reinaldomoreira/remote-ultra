package com.limelight.remote_ultra;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class LargeScreensTest {
    @Test
    public void unfoldedSquareDisplay_isLarge() {
        assertTrue(LargeScreens.isLarge(2005, 2005, 2.5f));
    }

    @Test
    public void tabletInEitherOrientation_isLarge() {
        assertTrue(LargeScreens.isLarge(1024, 768, 1));
        assertTrue(LargeScreens.isLarge(768, 1024, 1));
    }

    @Test
    public void displayOf600dp_isLarge() {
        assertTrue(LargeScreens.isLarge(1200, 1920, 2));
    }

    @Test
    public void phone_isNotLarge() {
        assertFalse(LargeScreens.isLarge(1080, 2400, 2.625f));
    }

    @Test
    public void largeScreen_turnsFreely() {
        assertTrue(LargeScreens.anyOrientation(35, true, false));
    }

    @Test
    public void phone_isLeftToUpstream() {
        assertFalse(LargeScreens.anyOrientation(35, false, false));
    }

    @Test
    public void whatNeedsLandscape_isLeftToUpstream() {
        assertFalse(LargeScreens.anyOrientation(35, true, true));
    }

    @Test
    public void beforeAndroid6_isLeftToUpstream() {
        assertFalse(LargeScreens.anyOrientation(22, true, false));
    }
}
