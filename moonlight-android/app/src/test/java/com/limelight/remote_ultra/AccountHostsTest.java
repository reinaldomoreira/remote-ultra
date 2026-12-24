package com.limelight.remote_ultra;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.ComputerDetails.AddressTuple;

import org.junit.After;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.Timeout;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.security.cert.X509Certificate;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.function.IntFunction;

import mockwebserver3.MockResponse;
import mockwebserver3.MockWebServer;
import okhttp3.tls.HandshakeCertificates;
import okhttp3.tls.HeldCertificate;

/** What the account may do to the list of computers. */
public class AccountHostsTest {
    @Rule
    public final Timeout timeout = Timeout.seconds(60);

    private static final AddressTuple LAN = new AddressTuple("192.0.2.7", 47989), VPN = new AddressTuple("198.51.100.7", 47989);

    private final X509Certificate certificate = new HeldCertificate.Builder().build().certificate();
    private final ComputerDetails computer = AccountHosts.computer("spki-1", "desk", certificate, List.of(LAN, VPN));

    @Test
    public void newComputer_isPairedByItsCertificate() {
        assertEquals("spki-1", computer.uuid);
        assertEquals("spki-1", computer.serverId);
        assertSame(certificate, computer.serverCert);
        assertEquals(LAN, computer.manualAddress);
        assertEquals(ComputerDetails.State.UNKNOWN, computer.state);
        assertNull(computer.pairState); // only the computer itself tells
    }

    @Test
    public void pinnedCertificate_isNeverReplaced() {
        X509Certificate other = new HeldCertificate.Builder().build().certificate();

        assertFalse(AccountHosts.pin(computer, other));
        assertSame(certificate, computer.serverCert);
    }

    @Test
    public void computerThatWasNotPaired_getsTheCertificate() {
        computer.serverCert = null;

        assertTrue(AccountHosts.pin(computer, certificate));
        assertSame(certificate, computer.serverCert);
    }

    @Test
    public void addressThatAnswers_replacesOneThatTheComputerGave() {
        assertTrue(AccountHosts.use(computer, VPN, List.of(LAN, VPN)));
        assertEquals(VPN, computer.manualAddress);
        assertNull(computer.remoteAddress);
    }

    @Test
    public void addressThatThePersonTyped_stays() {
        AddressTuple typed = new AddressTuple("desk.example", 47989);
        computer.manualAddress = typed;

        assertTrue(AccountHosts.use(computer, VPN, List.of(LAN, VPN)));
        assertEquals(typed, computer.manualAddress);
        assertEquals(VPN, computer.accountAddress);
    }

    @Test
    public void publicAddress_isNotReplacedByOneThatAnswers() {
        AddressTuple home = new AddressTuple("203.0.113.7", 47989);
        computer.manualAddress = new AddressTuple("desk.example", 47989);
        computer.remoteAddress = home;

        assertTrue(AccountHosts.use(computer, VPN, List.of(LAN, VPN)));
        assertEquals(home, computer.remoteAddress);
        assertEquals(VPN, computer.accountAddress);
        assertFalse(AccountHosts.use(computer, VPN, List.of(LAN, VPN)));
    }

    @Test
    public void addressThatIsKnown_changesNothing() {
        computer.manualAddress = new AddressTuple("desk.example", 47989);
        computer.localAddress = LAN;
        computer.remoteAddress = VPN;

        assertFalse(AccountHosts.use(computer, LAN, List.of(LAN)));
        assertEquals(VPN, computer.remoteAddress);
    }

    @Test
    public void computerThatIsOnline_keepsItsAddresses() {
        computer.state = ComputerDetails.State.ONLINE;

        assertFalse(AccountHosts.use(computer, VPN, List.of(LAN, VPN)));
        assertEquals(LAN, computer.manualAddress);
    }

    @Test
    public void deepestList_isReadAndWrittenByTheWorker() throws Exception {
        byte[] deepest = ("{\"a\":" + "[".repeat(1023) + "]".repeat(1023) + "}").getBytes(StandardCharsets.UTF_8);
        ExecutorService worker = AccountHosts.threads(1, AccountHosts.LIST_STACK);
        try {
            assertArrayEquals(deepest, worker.submit(() -> Json.parse(deepest).write()).get());
        } finally {
            worker.shutdownNow();
        }
    }

    // Whether a computer is at an address

    private final HeldCertificate held = new HeldCertificate.Builder().commonName("host").build();
    private final MockWebServer http = new MockWebServer(), https = new MockWebServer();

    @After
    public void end() {
        http.close();
        https.close();
    }

    /** info: given the port of HTTPS, what the computer answers without it. */
    private boolean answers(X509Certificate pinned, long limitMs, IntFunction<MockResponse> info, MockResponse proof) throws IOException {
        https.useHttps(new HandshakeCertificates.Builder().heldCertificate(held).build().sslSocketFactory());
        https.enqueue(proof);
        https.start();
        http.enqueue(info.apply(https.getPort()));
        http.start();
        return AccountHosts.answers(new AddressTuple("127.0.0.1", http.getPort()), pinned, new HostTrustTest.NoClientCertificate(), limitMs);
    }

    private static MockResponse.Builder info(int httpsPort) {
        return new MockResponse.Builder().body("<root status_code=\"200\"><HttpsPort>" + httpsPort + "</HttpsPort></root>");
    }

    private static MockResponse status(int code) {
        return new MockResponse.Builder().code(code).setHeader("Location", "/elsewhere").build();
    }

    @Test
    public void computerWithThePinnedCertificate_isFound() throws IOException {
        assertTrue(answers(held.certificate(), 30_000, port -> info(port).build(), status(200)));
    }

    @Test
    public void computerThatRefusesThisPhone_isFound() throws IOException {
        assertTrue(answers(held.certificate(), 30_000, port -> info(port).build(), status(401)));
    }

    @Test
    public void computerWithAnotherCertificate_isNotTheOne() throws IOException {
        assertFalse(answers(certificate, 30_000, port -> info(port).build(), status(200)));
        assertEquals(0, https.getRequestCount());
    }

    @Test
    public void redirectOfTheFirstAnswer_isNotFollowed() throws IOException {
        assertFalse(answers(held.certificate(), 30_000, port -> status(302), status(200)));
        assertEquals(1, http.getRequestCount());
        assertEquals(0, https.getRequestCount());
    }

    @Test
    public void redirectOfTheSecondAnswer_isNotFollowed() throws IOException {
        assertFalse(answers(held.certificate(), 30_000, port -> info(port).build(), status(302)));
        assertEquals(1, https.getRequestCount());
    }

    /** Each byte comes before the timeout of a read. Without a limit for all of them this takes hours. */
    @Test
    public void computerThatAnswersByteByByte_isGivenUp() throws IOException {
        assertFalse(answers(held.certificate(), 1000, port -> info(port).body("<root>" + " ".repeat(100_000))
                .throttleBody(1, 100, TimeUnit.MILLISECONDS).build(), status(200)));
    }
}
