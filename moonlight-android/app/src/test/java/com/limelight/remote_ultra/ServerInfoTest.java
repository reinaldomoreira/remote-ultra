package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertThrows;
import static org.junit.Assert.assertTrue;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.HostHttpResponseException;
import com.limelight.nvstream.http.NvHTTP;

import java.io.IOException;
import java.io.StringReader;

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
        return ask("<root status_code=\"200\"><hostname>office</hostname>" +
                "<HttpsPort>" + httpsPort + "</HttpsPort><ExternalPort>" + externalPort + "</ExternalPort>" +
                "<ExternalIP>203.0.113.2</ExternalIP><PairStatus>0</PairStatus><state>FREE</state></root>", question);
    }

    private static <T> T ask(String answer, Question<T> question) throws Exception {
        try (MockWebServer server = new MockWebServer()) {
            server.enqueue(new MockResponse.Builder().body(answer).build());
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
    public void redirect_isNotFollowed() throws Exception {
        try (MockWebServer elsewhere = new MockWebServer(); MockWebServer server = new MockWebServer()) {
            elsewhere.start();
            server.enqueue(new MockResponse.Builder().code(302).setHeader("Location", elsewhere.url("/serverinfo").toString()).build());
            server.start();
            NvHTTP http = new NvHTTP(new ComputerDetails.AddressTuple("127.0.0.1", server.getPort()), 0, null, null, new HostTrustTest.NoClientCertificate());

            assertThrows(IOException.class, () -> http.getComputerDetails(false));
            assertEquals(1, server.getRequestCount());
            assertEquals(0, elsewhere.getRequestCount());
        }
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

    private static int runningApp(String id) throws Exception {
        return ask("<root status_code=\"200\"><state>SUNSHINE_SERVER_BUSY</state><currentgame>" + id + "</currentgame></root>",
                http -> http.getCurrentGame(http.getServerInfo(true)));
    }

    @Test
    public void runningApp_isRead() throws Exception {
        assertEquals(7, runningApp("7"));
    }

    @Test
    public void runningAppThatIsNoNumber_isAnUnreadableAnswer() {
        assertThrows(IOException.class, () -> runningApp("x"));
    }

    @Test
    public void runningAppBeyondAnInt_isAnUnreadableAnswer() {
        assertThrows(IOException.class, () -> runningApp("4294967296"));
    }

    private static long codecs(String field) throws Exception {
        return ask("<root status_code=\"200\"><hostname>office</hostname>" + field + "</root>",
                http -> http.getServerCodecModeSupport(http.getServerInfo(true)));
    }

    @Test
    public void codecsThatAreNoNumber_areAnUnreadableAnswer() {
        assertThrows(IOException.class, () -> codecs("<ServerCodecModeSupport>x</ServerCodecModeSupport>"));
    }

    @Test
    public void codecsOfAnOlderHostThatNamesNone_areZero() throws Exception {
        assertEquals(0, codecs(""));
    }

    private static String access(String field) throws Exception {
        return ask("<root status_code=\"200\"><HttpsPort>47984</HttpsPort><PairStatus>1</PairStatus><state>FREE</state>" + field + "</root>",
                http -> http.getComputerDetails(http.getServerInfo(true))).remoteUltraAccess;
    }

    @Test
    public void limitedAccess_isRead() throws Exception {
        assertEquals("view", access("<RemoteUltraAccess>view</RemoteUltraAccess>"));
    }

    @Test
    public void accessThatTheHostDoesNotName_isNull() throws Exception {
        assertNull(access(""));
    }

    private static String gamepads(String field) throws Exception {
        return ask("<root status_code=\"200\"><HttpsPort>47984</HttpsPort><PairStatus>1</PairStatus><state>FREE</state>" + field + "</root>",
                http -> http.getComputerDetails(http.getServerInfo(true))).remoteUltraGamepads;
    }

    @Test
    public void missingGamepadDriver_isRead() throws Exception {
        assertEquals("no-driver", gamepads("<RemoteUltraGamepads>no-driver</RemoteUltraGamepads>"));
    }

    @Test
    public void gamepadsThatTheHostDoesNotName_areNull() throws Exception {
        assertNull(gamepads(""));
    }

    private static boolean ctrlAltDel(String field) throws Exception {
        return ask("<root status_code=\"200\"><HttpsPort>47984</HttpsPort><PairStatus>1</PairStatus><state>FREE</state>" + field + "</root>",
                http -> http.getComputerDetails(http.getServerInfo(true))).remoteUltraCtrlAltDel;
    }

    @Test
    public void ctrlAltDel_isRead() throws Exception {
        assertTrue(ctrlAltDel("<RemoteUltraCtrlAltDel>1</RemoteUltraCtrlAltDel>"));
    }

    @Test
    public void ctrlAltDelThatTheHostDoesNotName_isFalse() throws Exception {
        assertFalse(ctrlAltDel(""));
    }

    private static String version(String status) throws Exception {
        return ask("<root" + status + "><appversion>7.1.431.-1</appversion></root>",
                http -> http.getServerVersion(http.getServerInfo(true)));
    }

    @Test
    public void statusThatIsNoNumber_isAnUnreadableAnswer() {
        assertThrows(IOException.class, () -> version(" status_code=\"x\""));
    }

    @Test
    public void answerWithoutAStatus_isUnreadable() {
        assertThrows(IOException.class, () -> version(""));
    }

    @Test
    public void statusBeyondAnInt_isStillTheErrorOfTheHost() {
        assertEquals(-1, assertThrows(HostHttpResponseException.class, () -> version(" status_code=\"4294967295\"")).getErrorCode());
    }

    @Test
    public void appWithAnIdThatIsNoNumber_isLeftOut() throws Exception {
        assertEquals(1, NvHTTP.getAppListByReader(new StringReader("<root status_code=\"200\">" +
                "<App><AppTitle>Desktop</AppTitle><ID>1</ID></App><App><AppTitle>Game</AppTitle><ID>x</ID></App></root>")).size());
    }

    @Test
    public void textBeforeTheFirstApp_isSkipped() throws Exception {
        assertEquals(1, NvHTTP.getAppListByReader(new StringReader("<root status_code=\"200\">\n" +
                "<App><AppTitle>Desktop</AppTitle><ID>1</ID></App></root>")).size());
    }

    private static int majorVersion(String version) throws Exception {
        return ask("<root status_code=\"200\"><appversion>" + version + "</appversion></root>",
                http -> http.getServerMajorVersion(http.getServerInfo(true)));
    }

    @Test
    public void versionOfTheHost_isRead() throws Exception {
        assertEquals(7, majorVersion("7.1.431.-1"));
    }

    @Test
    public void versionThatIsNone_isAnUnreadableAnswer() {
        assertThrows(IOException.class, () -> majorVersion("7"));
    }
}
