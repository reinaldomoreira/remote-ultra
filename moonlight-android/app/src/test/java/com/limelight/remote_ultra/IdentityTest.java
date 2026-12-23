package com.limelight.remote_ultra;

import static org.junit.Assert.assertTrue;

import com.limelight.BuildConfig;

import org.junit.Test;

public class IdentityTest {
    // Written out, as it can never change once the app is published.
    // Under Moonlight's ID our crashes would count as Moonlight's, and it could not be installed beside it
    @Test
    public void applicationId_isOurs() {
        assertTrue(BuildConfig.APPLICATION_ID, BuildConfig.APPLICATION_ID.startsWith("io.github.reinaldomoreira.remoteultra"));
    }
}
