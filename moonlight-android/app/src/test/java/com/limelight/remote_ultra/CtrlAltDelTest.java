package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import mockwebserver3.MockResponse;
import mockwebserver3.MockWebServer;
import mockwebserver3.RecordedRequest;
import okhttp3.OkHttpClient;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.Timeout;

public class CtrlAltDelTest {
    private static final byte[] RI_KEY = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

    @Rule
    public final Timeout timeout = Timeout.seconds(60);

    private final MockWebServer server = new MockWebServer();

    @Before
    public void start() throws Exception {
        server.start();
    }

    @After
    public void stop() {
        server.close();
    }

    private boolean press(int answer) throws Exception {
        server.enqueue(new MockResponse.Builder().code(answer).build());
        return CtrlAltDel.press(new ClipboardWorker.Host(OkHttpClient::new, server.url("/")), RI_KEY);
    }

    @Test
    public void hostThatSupportsIt_offersItWithFullAccess() {
        assertTrue(CtrlAltDel.isOffered(true, null));
    }

    @Test
    public void limitedGuest_isNotOfferedIt() {
        assertFalse(CtrlAltDel.isOffered(true, "view"));
        assertFalse(CtrlAltDel.isOffered(true, "gamepad"));
    }

    @Test
    public void hostThatDoesNotReportIt_doesNotOfferIt() {
        assertFalse(CtrlAltDel.isOffered(false, null));
    }

    @Test
    public void request_isTheOneOfTheDesktopClient() throws Exception {
        assertTrue(press(204));

        RecordedRequest request = server.takeRequest();
        assertEquals("POST", request.getMethod());
        assertEquals("/remote-ultra/ctrl-alt-del", request.getTarget());
        assertEquals(ClipboardWorker.sessionToken(RI_KEY), request.getHeaders().get("X-Remote-Ultra-Session"));
    }

    @Test
    public void refusal_isReported() throws Exception {
        assertFalse(press(403));
        assertFalse(press(501));
    }
}
