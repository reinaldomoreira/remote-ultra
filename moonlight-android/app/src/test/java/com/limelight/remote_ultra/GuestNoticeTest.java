package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;

import com.limelight.R;

import org.junit.Test;

public class GuestNoticeTest {
    @Test
    public void viewOnly_isTold() {
        assertEquals(R.string.remote_ultra_view_only, GuestNotice.text("view", null));
    }

    @Test
    public void gamepadOnly_isTold() {
        assertEquals(R.string.remote_ultra_gamepad_only, GuestNotice.text("gamepad", null));
    }

    @Test
    public void hostThatNamesNoLimit_saysNothing() {
        assertEquals(0, GuestNotice.text(null, null));
    }

    @Test
    public void unknownAccess_saysNothing() {
        assertEquals(0, GuestNotice.text("full", null));
    }

    @Test
    public void streamThatComesBack_isNotToldAgain() {
        assertEquals(0, GuestNotice.text("view", "view"));
    }

    @Test
    public void accessThatChangedMeanwhile_isTold() {
        assertEquals(R.string.remote_ultra_gamepad_only, GuestNotice.text("gamepad", "view"));
    }
}
