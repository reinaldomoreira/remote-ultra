package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertThrows;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.HostHttpResponseException;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.http.PairingManager.PairState;

import java.io.IOException;
import java.security.cert.X509Certificate;

import javax.net.ssl.SSLException;

import mockwebserver3.MockResponse;
import mockwebserver3.MockWebServer;
import okhttp3.tls.HandshakeCertificates;
import okhttp3.tls.HeldCertificate;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.Timeout;

/** What a paired host that refuses us may say and change, and what an answer over plain HTTP may not. */
public class PairingRefusalTest {
    private static final String ENDED = "Your access to this computer has ended. Ask its owner to renew it.";
    private static final String NOT_PAIRED = "The client is not authorized. Certificate verification failed.";

    @Rule
    public final Timeout timeout = Timeout.seconds(60);

    private final HeldCertificate host = new HeldCertificate.Builder().commonName("host").build();
    private final X509Certificate pinned = host.certificate();
    private final MockWebServer https = new MockWebServer();
    private final MockWebServer http = new MockWebServer();

    @Before
    public void start() throws IOException {
        https.useHttps(new HandshakeCertificates.Builder().heldCertificate(host).build().sslSocketFactory());
        https.start();
        http.start();
    }

    @After
    public void stop() {
        https.close();
        http.close();
    }

    private static void answer(MockWebServer server, String body) {
        server.enqueue(new MockResponse.Builder().body(body).build());
    }

    private static String refused(String reason) {
        return "<root status_code=\"401\" status_message=\"" + reason + "\"/>";
    }

    /** From someone on the network who claims as much as possible. */
    private static String serverInfo(String name) {
        return "<root status_code=\"200\"><appversion>7.1.431.-1</appversion><hostname>" + name + "</hostname>" +
                "<HttpsPort>1</HttpsPort><ExternalPort>2</ExternalPort><mac>66:66:66:66:66:66</mac>" +
                "<LocalIP>10.6.6.6</LocalIP><ExternalIP>66.6.6.6</ExternalIP><PairStatus>1</PairStatus>" +
                "<currentgame>6</currentgame><state>MJOLNIR</state></root>";
    }

    private NvHTTP client(int httpsPort, X509Certificate pinned) throws IOException {
        return new NvHTTP(new ComputerDetails.AddressTuple("127.0.0.1", http.getPort()), httpsPort, null, pinned,
                new HostTrustTest.NoClientCertificate());
    }

    private ComputerDetails poll() throws Exception {
        return client(https.getPort(), pinned).getComputerDetails(true);
    }

    private ComputerDetails pollRefused(String reason) throws Exception {
        answer(https, refused(reason));
        answer(http, serverInfo("evil"));
        return poll();
    }

    private ComputerDetails known() {
        ComputerDetails known = new ComputerDetails();
        known.uuid = known.serverId = "id";
        known.name = "office";
        known.serverCert = pinned;
        known.pairState = PairState.PAIRED;
        known.localAddress = new ComputerDetails.AddressTuple("192.168.0.2", 47989);
        known.remoteAddress = new ComputerDetails.AddressTuple("203.0.113.2", 47989);
        known.macAddress = "02:00:00:00:00:02";
        known.externalPort = 47989;
        known.runningGameId = 5;
        return known;
    }

    @Test
    public void pairedHost_saysWhyItRefuses() throws Exception {
        assertEquals(ENDED, pollRefused(ENDED).refusal);
    }

    @Test
    public void refusal_outweighsAPairedStateOverHttp() throws Exception {
        assertEquals(PairState.NOT_PAIRED, pollRefused(ENDED).pairState);
    }

    @Test
    public void refusal_keepsThePortThatThePairedHostAnsweredAt() throws Exception {
        assertEquals(https.getPort(), pollRefused(ENDED).httpsPort);
    }

    @Test
    public void messageForEveryUnpairedClient_isNoReason() throws Exception {
        assertEquals("", pollRefused(NOT_PAIRED).refusal);
    }

    @Test
    public void nameOfAnHttpStatus_isNoReason() throws Exception {
        https.enqueue(new MockResponse.Builder().status("HTTP/1.1 401 Unauthorized").build());
        answer(http, serverInfo("evil"));
        assertEquals("", poll().refusal);
    }

    @Test
    public void hostThatAccepts_givesNoReason() throws Exception {
        answer(https, serverInfo("office"));
        ComputerDetails details = poll();
        assertNull(details.refusal);
        assertEquals(PairState.PAIRED, details.pairState);
    }

    @Test
    public void reasonOverHttp_isNotTheHosts() throws Exception {
        // The port is not known yet, so it is asked for over HTTP
        http.enqueue(new MockResponse.Builder().status("HTTP/1.1 401 " + ENDED).build());
        answer(http, serverInfo("evil"));
        assertThrows(HostHttpResponseException.class, () -> client(0, pinned).getComputerDetails(true));
    }

    @Test
    public void reasonFromAnotherCertificate_isNotTheHosts() {
        answer(https, refused(ENDED));
        answer(http, serverInfo("evil"));
        X509Certificate other = new HeldCertificate.Builder().commonName("host").build().certificate();
        assertThrows(SSLException.class, () -> client(https.getPort(), other).getComputerDetails(true));
        assertEquals(0, http.getRequestCount());
    }

    @Test
    public void unpairedHost_givesNoReason() throws Exception {
        answer(http, serverInfo("new"));
        assertNull(client(0, null).getComputerDetails(true).refusal);
    }

    @Test
    public void refusal_changesNothingElseWeKnow() throws Exception {
        ComputerDetails known = known();
        ComputerDetails answer = pollRefused(ENDED);
        // Reached from outside, by someone who claims that this is the address at home
        answer.activeAddress = new ComputerDetails.AddressTuple("10.6.6.6", http.getPort());
        known.update(answer);

        assertEquals(ENDED, known.refusal);
        assertEquals(PairState.NOT_PAIRED, known.pairState);
        assertEquals(ComputerDetails.State.ONLINE, known.state);
        assertEquals("office", known.name);
        assertEquals("192.168.0.2:47989", known.localAddress.toString());
        assertEquals("203.0.113.2:47989", known.remoteAddress.toString());
        assertEquals("02:00:00:00:00:02", known.macAddress);
        assertEquals(47989, known.externalPort);
        assertEquals(0, known.runningGameId);
        assertEquals(pinned, known.serverCert);
    }

    @Test
    public void refusal_goesAwayOnceTheHostAccepts() throws Exception {
        ComputerDetails known = known();
        known.update(pollRefused(ENDED));
        answer(https, serverInfo("renamed"));
        known.update(poll());

        assertNull(known.refusal);
        assertEquals(PairState.PAIRED, known.pairState);
        assertEquals("renamed", known.name);
    }

    @Test
    public void hostThatMoved_isKeptAtTheAddressWhereItRefused() throws Exception {
        ComputerDetails known = known();
        ComputerDetails answer = pollRefused(ENDED);
        answer.activeAddress = answer.localAddress = new ComputerDetails.AddressTuple("192.168.0.9", 47989);
        known.update(answer);

        assertEquals("192.168.0.9:47989", known.localAddress.toString());
    }

    @Test
    public void answerFromBeforeThePairing_isIgnored() throws Exception {
        answer(http, serverInfo("evil"));
        ComputerDetails known = known();
        known.update(client(0, null).getComputerDetails(true));

        assertEquals("office", known.name);
        assertEquals("02:00:00:00:00:02", known.macAddress);
    }

    @Test
    public void copyOfARefusedHost_isComplete() throws Exception {
        ComputerDetails known = known();
        known.update(pollRefused(ENDED));
        ComputerDetails copy = new ComputerDetails(known);

        assertEquals("office", copy.name);
        assertEquals(ENDED, copy.refusal);
    }

    @Test
    public void addressesOfTheFirstAnswerOverHttp_areForgotten() throws Exception {
        answer(http, serverInfo("evil"));
        ComputerDetails found = client(0, null).getComputerDetails(true);
        ComputerDetails beforeHttp = new ComputerDetails();
        beforeHttp.localAddress = new ComputerDetails.AddressTuple("192.168.0.2", 47989);
        PairingRefusal.forgetHttpAnswer(found, beforeHttp);

        assertSame(beforeHttp.localAddress, found.localAddress);
        assertNull(found.remoteAddress);
        assertNull(found.macAddress);
    }

    @Test
    public void reason_isOneLineOfPlainText() {
        assertEquals("Ask the owner", PairingRefusal.reason(" Ask\n\tthe \u202E\u0007 owner "));
    }

    @Test
    public void reason_isLimited() {
        assertEquals(300, PairingRefusal.reason("x".repeat(1000)).length());
    }

    @Test
    public void missingReason_isEmpty() {
        assertEquals("", PairingRefusal.reason(null));
    }
}
