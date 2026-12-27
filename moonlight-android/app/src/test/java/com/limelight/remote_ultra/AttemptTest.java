package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import com.limelight.nvstream.jni.MoonBridge;

import org.junit.Test;

/** The cases of moonlight-qt/tests/remote_ultra/tst_reconnect.cpp. */
public class AttemptTest {
    private static final long NOW = 1000000000;
    private static final int BITRATE = 20000;
    private static final int REFUSED = 111;
    private static final int UNREACHABLE = 101;
    private static final Attempt REOPENED = new Attempt(NOW + 60000, NOW, 0, 0);
    private static final Attempt LOWERED = new Attempt(NOW + 60000, NOW, 40000, 80000);

    private static boolean retries(int errorCode, boolean streamed, Attempt current) {
        return Attempt.afterTermination(current, errorCode, streamed ? 5000 : -1, BITRATE, NOW) != null;
    }

    @Test
    public void lossWhileStreaming_reopens() {
        assertTrue(retries(-1, true, null));
        assertTrue(retries(UNREACHABLE, true, null));
    }

    @Test
    public void lossBeforeTheFirstFrame_reopensOnlyAnAttempt() {
        assertFalse(retries(-1, false, null));
        assertFalse(retries(UNREACHABLE, false, null));
        assertTrue(retries(-1, false, REOPENED));
    }

    @Test
    public void noVideoTraffic_reopensOnlyAnAttempt() {
        assertFalse(retries(MoonBridge.ML_ERROR_NO_VIDEO_TRAFFIC, false, null));
        assertTrue(retries(MoonBridge.ML_ERROR_NO_VIDEO_TRAFFIC, false, REOPENED));
    }

    @Test
    public void reasonFromTheHost_staysClosed() {
        assertFalse(retries(MoonBridge.ML_ERROR_GRACEFUL_TERMINATION, true, REOPENED));
        assertFalse(retries(MoonBridge.ML_ERROR_UNEXPECTED_EARLY_TERMINATION, false, REOPENED));
        assertFalse(retries(MoonBridge.ML_ERROR_PROTECTED_CONTENT, true, REOPENED));
        assertFalse(retries(MoonBridge.ML_ERROR_FRAME_CONVERSION, true, REOPENED));
        assertFalse(retries(0x800e9999, true, REOPENED));
    }

    @Test
    public void hostAsksToReopen_reopens() {
        assertTrue(retries(Attempt.HOST_ASKS_TO_REOPEN, true, null));
    }

    @Test
    public void signOutOnTheHost_reopensOnceTheHostStarted() {
        assertFalse(Attempt.endedByHost(Attempt.HOST_SIGNED_OUT, 50));
        Attempt next = Attempt.afterTermination(null, Attempt.HOST_SIGNED_OUT, 5000, BITRATE, NOW);

        assertEquals(NOW + Attempt.WINDOW_MS, next.deadline);
        assertEquals(Attempt.SIGN_OUT_DELAY_MS, next.delay(NOW));
    }

    @Test
    public void disconnectWhileDataFlowed_isAnEnd() {
        assertTrue(Attempt.endedByHost(-1, 50));
        assertTrue(Attempt.endedByHost(-1, 2500));
        assertTrue(Attempt.endedByHost(REFUSED, 1200));
        assertTrue(Attempt.endedByHost(0x0200, 50));
    }

    @Test
    public void disconnectAfterSilenceOrWithoutNetwork_isAnOutage() {
        assertFalse(Attempt.endedByHost(-1, 10000));
        assertFalse(Attempt.endedByHost(REFUSED, 10000));
        assertFalse(Attempt.endedByHost(UNREACHABLE, 50));
    }

    @Test
    public void sendRefusedByThePhone_isAnOutage() {
        for (int errno : new int[] { 1, 13, 22, 103 }) { // EPERM, EACCES, EINVAL, ECONNABORTED
            assertFalse("errno " + errno, Attempt.endedByHost(errno, 50));
        }
    }

    @Test
    public void codesWithAMeaning_areLeftToAfterTermination() {
        assertFalse(Attempt.endedByHost(Attempt.HOST_ASKS_TO_REOPEN, 50));
        assertFalse(Attempt.endedByHost(MoonBridge.ML_ERROR_NO_VIDEO_FRAME, 50));
    }

    @Test
    public void firstLoss_opensAWindowAtOnce() {
        Attempt next = Attempt.afterTermination(null, -1, 0, BITRATE, NOW);

        assertEquals(NOW + Attempt.WINDOW_MS, next.deadline);
        assertEquals(0, next.delay(NOW));
        assertEquals(0, next.bitrateKbps);
    }

    @Test
    public void shortStream_keepsTheWindow() {
        Attempt current = new Attempt(NOW + 1, NOW - 50000, 0, 0);

        assertEquals(NOW + 1, Attempt.afterTermination(current, -1, Attempt.STABLE_MS - 1, BITRATE, NOW).deadline);
    }

    @Test
    public void stableStream_opensANewWindow() {
        Attempt expired = new Attempt(NOW - 1, NOW - 50000, 0, 0);

        assertEquals(NOW + Attempt.WINDOW_MS, Attempt.afterTermination(expired, -1, Attempt.STABLE_MS, BITRATE, NOW).deadline);
    }

    @Test
    public void streamThatAlwaysFails_endsWithTheWindow() {
        long now = NOW;
        Attempt next = Attempt.afterTermination(null, -1, 1000, BITRATE, now);
        for (int streams = 0; next != null && streams < 1000; streams++) {
            now += 1000;
            next = Attempt.afterTermination(next, -1, 1000, BITRATE, now);
        }

        assertNull(next);
        assertEquals(NOW + Attempt.WINDOW_MS, now);
    }

    @Test
    public void unusableVideo_halvesTheBitrate() {
        Attempt next = Attempt.afterTermination(null, MoonBridge.ML_ERROR_NO_VIDEO_FRAME, -1, 20000, NOW);

        assertEquals(10000, next.bitrateKbps);
        assertEquals(20000, next.fullBitrateKbps);
    }

    @Test
    public void unusableVideo_staysAboveTheMinimum() {
        assertEquals(500, Attempt.afterTermination(null, MoonBridge.ML_ERROR_NO_VIDEO_FRAME, -1, 800, NOW).bitrateKbps);
    }

    @Test
    public void unusableVideo_neverRaisesTheBitrate() {
        Attempt next = Attempt.afterTermination(null, MoonBridge.ML_ERROR_NO_VIDEO_FRAME, -1, 300, NOW);

        assertEquals(300, next.bitrateKbps);
        assertEquals(0, next.fullBitrateKbps);
    }

    @Test
    public void loweringAgain_remembersTheFirstBitrate() {
        Attempt next = Attempt.afterTermination(LOWERED, MoonBridge.ML_ERROR_NO_VIDEO_FRAME, -1, 40000, NOW);

        assertEquals(20000, next.bitrateKbps);
        assertEquals(80000, next.fullBitrateKbps);
    }

    @Test
    public void shortStream_staysLowered() {
        Attempt next = Attempt.afterTermination(LOWERED, -1, Attempt.STABLE_MS - 1, 40000, NOW);

        assertEquals(40000, next.bitrateKbps);
        assertEquals(80000, next.fullBitrateKbps);
    }

    @Test
    public void stableStream_restoresTheBitrate() {
        Attempt next = Attempt.afterTermination(LOWERED, -1, Attempt.STABLE_MS, 40000, NOW);

        assertEquals(80000, next.bitrateKbps);
        assertEquals(0, next.fullBitrateKbps);
    }

    @Test
    public void failedLaunchOfTheUser_isNotRetried() {
        assertNull(Attempt.afterFailedLaunch(null, NOW));
    }

    @Test
    public void failedAttempt_waitsForTheHost() {
        Attempt next = Attempt.afterFailedLaunch(LOWERED, NOW);

        assertEquals(LOWERED.deadline, next.deadline);
        assertEquals(40000, next.bitrateKbps);
        assertEquals(80000, next.fullBitrateKbps);
        assertEquals(10000, next.delay(NOW));
        assertEquals(50000, next.seekTimeout(NOW));
    }

    @Test
    public void failedAttempt_givesUpIfTheWaitPassesTheDeadline() {
        assertNull(Attempt.afterFailedLaunch(new Attempt(NOW + Attempt.FAILED_LAUNCH_DELAY_MS, NOW, 0, 0), NOW));
    }

    @Test
    public void lateAttempt_stillLooksForTheHost() {
        assertEquals(5000, new Attempt(NOW - 1, NOW - 5000, 0, 0).seekTimeout(NOW));
    }

    @Test
    public void onlyADesktop_startsAgain() {
        assertTrue(Attempt.mayStart("Desktop", false));
        assertTrue(Attempt.mayStart("Monitor 1: DELL (primary, 2560x1440)", true));
        assertFalse(Attempt.mayStart("Steam Big Picture", false));
    }

    @Test
    public void returnToTheApp_opensWithTheSettingsOfTheUser() {
        Attempt fresh = Attempt.fresh(NOW);

        assertEquals(0, fresh.bitrateKbps);
        assertEquals(Attempt.WINDOW_MS, fresh.seekTimeout(NOW));
    }

    @Test
    public void returnAfterTheLimit_staysClosed() {
        assertTrue(Attempt.mayReturn(NOW, NOW + Attempt.RETURN_LIMIT_MS - 1));
        assertFalse(Attempt.mayReturn(NOW, NOW + Attempt.RETURN_LIMIT_MS));
    }
}
