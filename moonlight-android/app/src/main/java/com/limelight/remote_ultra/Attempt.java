package com.limelight.remote_ultra;

import com.limelight.nvstream.jni.MoonBridge;

/**
 * One try to bring back a lost stream, and the rules for making it. Same limits as moonlight-qt/app/remote_ultra/reconnect.cpp.
 * Times are in ms since the phone started. No Android classes, so that the tests run without a phone.
 */
final class Attempt {
    static final long WINDOW_MS = 120000; // how long to keep trying
    static final long STABLE_MS = 30000; // a stream that lasted this long earns a new window
    static final long FAILED_LAUNCH_DELAY_MS = 10000; // the host drops a launch that nobody used after this long
    static final long MIN_SEEK_MS = 5000;
    static final long OUTAGE_MS = 8000; // common-c takes 10 s without an answer to notice that the network is gone
    static final int MIN_BITRATE_KBPS = 500;
    static final long RETURN_LIMIT_MS = 600000; // after this the user may have come back for something else

    /** The host's reason to end a stream that must connect again. Same as REOPEN_REASON in sunshine/src/stream.cpp. */
    static final int HOST_ASKS_TO_REOPEN = 0xA0520001;
    /** The same because the person signed out. Same as in sunshine/src/remote_ultra/sign_out.h. */
    static final int HOST_SIGNED_OUT = 0xA0520002;
    static final long SIGN_OUT_DELAY_MS = 3000; // the host's service waits this long before it starts the host again

    final long deadline;
    final long notBefore;
    /** For the next stream only. 0: what the settings say. */
    final int bitrateKbps;
    /** What the user chose, if the next stream uses less. 0: not lowered. */
    final int fullBitrateKbps;

    Attempt(long deadline, long notBefore, int bitrateKbps, int fullBitrateKbps) {
        this.deadline = deadline;
        this.notBefore = notBefore;
        this.bitrateKbps = bitrateKbps;
        this.fullBitrateKbps = fullBitrateKbps;
    }

    /** With all the time there is, and the quality from the settings. */
    static Attempt fresh(long now) {
        return new Attempt(now + WINDOW_MS, now, 0, 0);
    }

    long delay(long now) {
        return Math.max(0, notBefore - now);
    }

    /** Counted from the end of the delay. */
    long seekTimeout(long now) {
        return Math.max(MIN_SEEK_MS, deadline - Math.max(now, notBefore));
    }

    /** Phones refuse to send for more reasons than a desktop does, such as a VPN or a Wi-Fi address that is gone. */
    private static boolean failedOnThisPhone(int errorCode) {
        // The errno values of Linux; only ECONNRESET and ECONNREFUSED can come from the host
        return errorCode > 0 && errorCode <= 133 && errorCode != 104 && errorCode != 111;
    }

    /**
     * Whether the host, or another device through it, closed a connection that worked. The host may just disconnect,
     * which common-c reports like a lost network.
     * @param silentMs since the last video or audio, or since the connection if there was none
     */
    static boolean endedByHost(int errorCode, long silentMs) {
        // The other positive codes don't tell: a refused packet follows the host's goodbye, and old versions of GFE
        // give their own reasons as positive numbers
        return errorCode >= -1 && silentMs < OUTAGE_MS && !failedOnThisPhone(errorCode);
    }

    /**
     * @param current the attempt that opened this stream, or null
     * @param streamedMs from the first to the last frame, or -1 if there was none
     * @param bitrateKbps of this stream
     * @return null to leave the stream closed
     */
    static Attempt afterTermination(Attempt current, int errorCode, long streamedMs, int bitrateKbps, long now) {
        boolean stable = streamedMs >= STABLE_MS;
        int full = current != null ? current.fullBitrateKbps : 0;
        int next = current != null ? current.bitrateKbps : 0;
        if (stable && full != 0) {
            next = full;
            full = 0;
        }

        switch (errorCode) {
            case MoonBridge.ML_ERROR_NO_VIDEO_FRAME:
                next = Math.min(bitrateKbps, Math.max(MIN_BITRATE_KBPS, bitrateKbps / 2));
                if (full == 0 && next < bitrateKbps) {
                    full = bitrateKbps;
                }
                break;
            case MoonBridge.ML_ERROR_NO_VIDEO_TRAFFIC:
                if (current == null) {
                    return null; // the ports are probably closed, which another try doesn't change
                }
                break;
            case HOST_ASKS_TO_REOPEN:
            case HOST_SIGNED_OUT:
                break;
            default:
                // Below -1 are the reasons that the host gave
                if (errorCode == MoonBridge.ML_ERROR_GRACEFUL_TERMINATION || errorCode < -1
                        || (streamedMs < 0 && current == null)) {
                    return null;
                }
                break;
        }

        // Without STABLE_MS, a stream that always fails right after it starts would reopen forever
        long deadline = current != null && !stable ? current.deadline : now + WINDOW_MS;
        long notBefore = errorCode == HOST_SIGNED_OUT ? now + SIGN_OUT_DELAY_MS : now;
        return now < deadline ? new Attempt(deadline, notBefore, next, full) : null;
    }

    /**
     * The connection could not be established. Only an attempt tries again: the user is waiting for the result of a
     * launch of their own.
     */
    static Attempt afterFailedLaunch(Attempt current, long now) {
        if (current == null || now + FAILED_LAUNCH_DELAY_MS >= current.deadline) {
            return null;
        }
        return new Attempt(current.deadline, now + FAILED_LAUNCH_DELAY_MS, current.bitrateKbps, current.fullBitrateKbps);
    }

    /** Whether the user came back to the app soon enough to go on with the stream they left. */
    static boolean mayReturn(long leftAt, long now) {
        return now - leftAt < RETURN_LIMIT_MS;
    }

    /** Whether to start again an app that ended while the connection was lost. */
    static boolean mayStart(String appName, boolean isMonitor) {
        return isMonitor || "Desktop".equalsIgnoreCase(appName);
    }
}
