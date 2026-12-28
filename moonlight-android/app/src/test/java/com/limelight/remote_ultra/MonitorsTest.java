package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import com.limelight.nvstream.http.NvApp;

import org.junit.Test;

import java.util.Arrays;

public class MonitorsTest {
    private static NvApp app(String tag, String text) {
        NvApp app = new NvApp("name");
        Monitors.readField(app, tag, text);
        return app;
    }

    @Test
    public void markedEntry_opensBesideRunningApp() {
        assertTrue(Monitors.opensBesideRunningApp(app("RemoteUltraMonitor", "1")));
        assertTrue(Monitors.opensBesideRunningApp(app("RemoteUltraMonitor", "2")));
    }

    @Test
    public void entryOfStockHost_isNoMonitor() {
        assertFalse(Monitors.opensBesideRunningApp(app("IsHdrSupported", "1")));
    }

    @Test
    public void unknownKind_isNoMonitor() {
        assertFalse(Monitors.opensBesideRunningApp(app("RemoteUltraMonitor", "3")));
    }

    @Test
    public void compare_putsMonitorsFirst() {
        NvApp monitor = app("RemoteUltraMonitor", "1");
        NvApp game = app("IsHdrSupported", "1");
        assertTrue(Monitors.compare(monitor, game) < 0);
        assertTrue(Monitors.compare(game, monitor) > 0);
    }

    @Test
    public void compare_leavesTwoOfAKindToTheirNames() {
        assertEquals(0, Monitors.compare(app("ID", "1"), app("ID", "2")));
        assertEquals(0, Monitors.compare(app("RemoteUltraMonitor", "1"), app("RemoteUltraMonitor", "2")));
    }

    @Test
    public void sections_withoutMonitorsAreThePlainList() {
        assertEquals(Arrays.asList(0, 1, 2), MonitorSections.cells(0, 3, 2));
    }

    @Test
    public void sections_startEachKindInARowOfItsOwn() {
        assertEquals(Arrays.asList(
                MonitorSections.MONITORS_HEADING, MonitorSections.EMPTY_HEADING, MonitorSections.EMPTY_HEADING,
                0, 1, MonitorSections.EMPTY_TILE,
                MonitorSections.APPS_HEADING, MonitorSections.EMPTY_HEADING, MonitorSections.EMPTY_HEADING,
                2), MonitorSections.cells(2, 3, 3));
    }

    @Test
    public void sections_withFullRowsOfMonitorsAddNoEmptyTile() {
        assertEquals(Arrays.asList(
                MonitorSections.MONITORS_HEADING, MonitorSections.EMPTY_HEADING, 0, 1), MonitorSections.cells(2, 2, 2));
    }

    @Test
    public void appFrom_skipsHeadingsAndEmptyTiles() {
        assertEquals(0, MonitorSections.appFrom(MonitorSections.cells(1, 3, 2), 0));
        assertEquals(1, MonitorSections.appFrom(MonitorSections.cells(1, 3, 2), 3));
    }

    @Test
    public void appFrom_afterTheLastApp_isNone() {
        assertEquals(-1, MonitorSections.appFrom(MonitorSections.cells(1, 1, 2), 3));
        assertEquals(-1, MonitorSections.appFrom(MonitorSections.cells(0, 0, 2), 0));
    }
}
