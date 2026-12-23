package com.limelight;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.PairingManager.PairState;

import org.junit.Test;

public class PcViewTest {
    private static ComputerDetails unchecked() {
        ComputerDetails details = new ComputerDetails();
        details.name = "pc";
        return details;
    }

    @Test
    public void checkThatFindsNothingNewDoesNotRefreshTheList() {
        ComputerDetails details = unchecked();
        PcView.ComputerObject computer = new PcView.ComputerObject(details);
        details.runningGameId = 1; // not shown

        assertFalse(computer.update(details));
    }

    @Test
    public void changeInPlaceRefreshesTheList() {
        ComputerDetails details = unchecked();
        PcView.ComputerObject computer = new PcView.ComputerObject(details);
        details.state = ComputerDetails.State.ONLINE;
        details.pairState = PairState.NOT_PAIRED;

        assertEquals(ComputerDetails.State.UNKNOWN, computer.shown.state);
        assertTrue(computer.update(details));
        assertEquals(ComputerDetails.State.ONLINE, computer.shown.state);
    }
}
