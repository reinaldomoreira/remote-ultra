package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;

import com.limelight.R;

import org.junit.Test;

public class GamepadNoticeTest {
    @Test
    public void hostWithoutTheDriver_isTold() {
        assertEquals(R.string.remote_ultra_no_gamepad_driver, GamepadNotice.text("no-driver", null));
    }

    @Test
    public void macHost_isTold() {
        assertEquals(R.string.remote_ultra_no_gamepads_on_mac, GamepadNotice.text("unsupported", null));
    }

    @Test
    public void gamepadOnlyGuest_isTold() {
        assertEquals(R.string.remote_ultra_no_gamepad_driver, GamepadNotice.text("no-driver", "gamepad"));
    }

    @Test
    public void viewOnlyGuest_isNotTold() {
        assertEquals(0, GamepadNotice.text("no-driver", "view"));
    }

    @Test
    public void hostWithGamepads_saysNothing() {
        assertEquals(0, GamepadNotice.text("yes", null));
    }

    @Test
    public void hostThatDoesNotReport_saysNothing() {
        assertEquals(0, GamepadNotice.text(null, null));
    }
}
