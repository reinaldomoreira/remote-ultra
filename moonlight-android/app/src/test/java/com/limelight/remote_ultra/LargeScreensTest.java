package com.limelight.remote_ultra;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class LargeScreensTest {
    @Test
    public void unfoldedSquareDisplay_turnsFreely() {
        assertTrue(LargeScreens.anyOrientation(35, 2005, 2005, 2.5f, false));
    }

    @Test
    public void tabletInEitherOrientation_turnsFreely() {
        assertTrue(LargeScreens.anyOrientation(35, 1024, 768, 1, false));
        assertTrue(LargeScreens.anyOrientation(35, 768, 1024, 1, false));
    }

    @Test
    public void displayOf600dp_turnsFreely() {
        assertTrue(LargeScreens.anyOrientation(35, 1200, 1920, 2, false));
    }

    @Test
    public void phone_isLeftToUpstream() {
        assertFalse(LargeScreens.anyOrientation(35, 1080, 2400, 2.625f, false));
    }

    @Test
    public void gamepadOnTheScreen_isLeftToUpstream() {
        assertFalse(LargeScreens.anyOrientation(35, 1024, 768, 1, true));
    }

    @Test
    public void beforeAndroid6_isLeftToUpstream() {
        assertFalse(LargeScreens.anyOrientation(22, 1024, 768, 1, false));
    }
}
