package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertThrows;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvHTTP;

import java.io.IOException;

import mockwebserver3.MockResponse;
import mockwebserver3.MockWebServer;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.Timeout;

/** Answers of a computer that is looked for. Whoever looks takes an IOException for a computer that is offline. */
public class ServerInfoTest {
    @Rule
    public final Timeout timeout = Timeout.seconds(60);

    private interface Question<T> {
        T ask(NvHTTP http) throws Exception;
    }

    private static ComputerDetails poll(String httpsPort, String externalPort) throws Exception {
        return ask(httpsPort, externalPort, http -> http.getComputerDetails(false));
    }

    private static <T> T ask(String httpsPort, String externalPort, Question<T> question) throws Exception {
        try (MockWebServer server = new MockWebServer()) {
            server.enqueue(new MockResponse.Builder().body("<root status_code=\"200\"><hostname>office</hostname>" +
                    "<HttpsPort>" + httpsPort + "</HttpsPort><ExternalPort>" + externalPort + "</ExternalPort>" +
                    "<ExternalIP>203.0.113.2</ExternalIP><PairStatus>0</PairStatus><state>FREE</state></root>").build());
            server.start();
            return question.ask(new NvHTTP(new ComputerDetails.AddressTuple("127.0.0.1", server.getPort()), 0, null, null,
                    new HostTrustTest.NoClientCertificate()));
        }
    }

    @Test
    public void readableAnswer_isRead() throws Exception {
        assertEquals(47984, poll("47984", "47989").httpsPort);
    }

    @Test
    public void httpsPortThatIsNoNumber_isAnUnreadableAnswer() {
        assertThrows(IOException.class, () -> poll("x", "47989"));
    }

    @Test
    public void externalPortThatIsNoNumber_isAnUnreadableAnswer() {
        assertThrows(IOException.class, () -> poll("47984", "x"));
    }

    @Test
    public void externalPortThatIsNone_isAnUnreadableAnswer() {
        assertThrows(IOException.class, () -> poll("47984", "-1"));
    }

    @Test
    public void pairingWithAnHttpsPortThatIsNoNumber_fails() {
        assertThrows(IOException.class, () -> ask("x", "47989", NvHTTP::getPairState));
    }

    @Test
    public void requestToAnHttpsPortThatIsTooHigh_fails() {
        assertThrows(IOException.class, () -> ask("65536", "47989", NvHTTP::getAppListRaw));
    }

    @Test
    public void streamFromAHostWithAnExternalPortThatIsNoNumber_fails() {
        assertThrows(IOException.class, () -> ask("47984", "x", http -> http.getComputerDetails(http.getServerInfo(true))));
    }
}
