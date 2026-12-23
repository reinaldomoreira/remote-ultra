package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;

import android.content.SharedPreferences;

import com.limelight.nvstream.jni.MoonBridge;

import org.junit.Test;

import java.lang.reflect.Proxy;

public class InternetTest {
    // Any contact would need the native library, which these tests do not have, and so fail
    @Test
    public void switchedOff_contactsNoServer() {
        SharedPreferences off = (SharedPreferences) Proxy.newProxyInstance(getClass().getClassLoader(),
                new Class<?>[] {SharedPreferences.class}, (proxy, method, args) -> !Internet.SETTING.equals(args[0]));

        assertNull(Internet.findExternalAddress(off));
        assertEquals(MoonBridge.ML_TEST_RESULT_INCONCLUSIVE, Internet.testClientConnectivity(off, MoonBridge.ML_PORT_FLAG_ALL));
    }
}
