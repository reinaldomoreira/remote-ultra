package com.limelight.remote_ultra;

import android.content.Context;

import com.limelight.R;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.PairingManager;

/**
 * A paired host that refuses us, as when a guest's time has ended. Only the host with the pinned certificate can do so
 * and give a reason; the server info that follows comes over plain HTTP, so it changes nothing of what we know.
 */
public final class PairingRefusal {
    private static final int MAX_LENGTH = 300;
    // What Sunshine and GFE say to every client that is not paired: no reason worth showing
    private static final String NOT_PAIRED = "The client is not authorized. Certificate verification failed.";

    private PairingRefusal() {}

    /** The host's reason as plain text for the user; empty if it gave none of its own. */
    public static String reason(String message) {
        if (message == null || message.equals(NOT_PAIRED)) {
            return "";
        }
        String text = message.replaceAll("[^!-~]+", " ").trim();
        return text.substring(0, Math.min(text.length(), MAX_LENGTH));
    }

    public static boolean hasReason(ComputerDetails computer) {
        return !reasonOf(computer).isEmpty();
    }

    /** Why a computer that is not paired can't be used. */
    public static String message(Context context, ComputerDetails computer) {
        String reason = reasonOf(computer);
        return !reason.isEmpty() ? reason : context.getString(R.string.scut_not_paired);
    }

    private static String reasonOf(ComputerDetails computer) {
        String refusal = computer.refusal; // read once: the polling thread changes it
        return refusal != null ? refusal : "";
    }

    /** Before a known host's answer over HTTPS is taken: no address of the first one, over HTTP, may fill its gaps. */
    public static void forgetHttpAnswer(ComputerDetails found, ComputerDetails beforeHttp) {
        found.localAddress = beforeHttp.localAddress;
        found.remoteAddress = beforeHttp.remoteAddress;
        found.macAddress = beforeHttp.macAddress;
    }

    /** For {@link ComputerDetails#update}: true if the answer came over plain HTTP and the computer is paired. */
    public static boolean handleUpdate(ComputerDetails known, ComputerDetails answer) {
        if (known.serverCert == null) {
            return false;
        }
        if (answer.refusal == null) {
            // Paired while this answer was on its way
            return answer.serverCert == null && !answer.isCaTrustedIdentity();
        }

        // What the pinned certificate proved: who refuses, and at which address
        known.state = answer.state;
        known.pairState = PairingManager.PairState.NOT_PAIRED;
        known.refusal = answer.refusal;
        known.runningGameId = 0; // not ours to know any more
        known.httpsPort = answer.httpsPort;
        if (answer.serverCert != null) {
            known.serverCert = answer.serverCert; // renewed with the same key
        }
        if (answer.serverId != null && !answer.serverId.isEmpty()) {
            known.serverId = answer.serverId;
        }
        if (answer.manualAddress != null) {
            known.manualAddress = answer.manualAddress; // typed by the user
        }
        if (answer.activeAddress != null) {
            known.activeAddress = answer.activeAddress;
            if (answer.activeAddress.equals(answer.localAddress)) {
                known.localAddress = answer.localAddress;
            }
            if (answer.activeAddress.equals(answer.ipv6Address)) {
                known.ipv6Address = answer.ipv6Address;
            }
        }
        return true;
    }
}
