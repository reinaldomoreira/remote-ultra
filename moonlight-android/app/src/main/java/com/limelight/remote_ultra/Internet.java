package com.limelight.remote_ultra;

import android.content.Context;
import android.content.SharedPreferences;
import android.preference.PreferenceManager;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.jni.MoonBridge;
import com.limelight.utils.ServerHelper;

/** Contact with servers other than the user's own computers needs their consent. PRIVACY.md lists every contact: update it when one is added. */
public final class Internet {
    static final String SETTING = "remote_ultra_contact_internet";

    private Internet() {}

    public static boolean allowed(Context context) {
        return allowed(PreferenceManager.getDefaultSharedPreferences(context));
    }

    /** This network's public address, or null. */
    public static String findExternalAddress(Context context) {
        return findExternalAddress(PreferenceManager.getDefaultSharedPreferences(context));
    }

    /** Which of these ports the network blocks, or ML_TEST_RESULT_INCONCLUSIVE. */
    public static int testClientConnectivity(Context context, int portFlags) {
        return testClientConnectivity(PreferenceManager.getDefaultSharedPreferences(context), portFlags);
    }

    static boolean allowed(SharedPreferences prefs) {
        return prefs.getBoolean(SETTING, true);
    }

    static String findExternalAddress(SharedPreferences prefs) {
        return allowed(prefs) ? NvConnection.findExternalAddressForMdns("stun.moonlight-stream.org", 3478) : null;
    }

    static int testClientConnectivity(SharedPreferences prefs, int portFlags) {
        return allowed(prefs) ? MoonBridge.testClientConnectivity(ServerHelper.CONNECTION_TEST_SERVER, 443, portFlags) : MoonBridge.ML_TEST_RESULT_INCONCLUSIVE;
    }
}
