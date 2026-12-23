package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertThrows;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.LimelightCryptoProvider;
import com.limelight.nvstream.http.NvHTTP;

import java.io.IOException;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;

import javax.net.ssl.HostnameVerifier;
import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.SSLException;

import mockwebserver3.MockResponse;
import mockwebserver3.MockWebServer;
import okhttp3.Request;
import okhttp3.Response;
import okhttp3.internal.tls.OkHostnameVerifier;
import okhttp3.tls.HandshakeCertificates;
import okhttp3.tls.HeldCertificate;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.junit.rules.Timeout;

/** Which certificates the app accepts from a host, on a system that trusts one authority. */
public class HostTrustTest {
    private static final String TRUST_STORE = "javax.net.ssl.trustStore";

    @Rule
    public final Timeout timeout = Timeout.seconds(60);
    @Rule
    public final TemporaryFolder folder = new TemporaryFolder();

    private final HeldCertificate authority = new HeldCertificate.Builder().certificateAuthority(0).build();
    private final HeldCertificate issued = new HeldCertificate.Builder()
            .addSubjectAlternativeName("127.0.0.1").signedBy(authority).build();
    private final HeldCertificate selfSigned = new HeldCertificate.Builder().commonName("host").build();
    private final MockWebServer server = new MockWebServer();
    private HostnameVerifier systemVerifier;
    private String systemStore;

    @Before
    public void trustTheAuthority() throws Exception {
        KeyStore store = KeyStore.getInstance("JKS");
        store.load(null, null);
        store.setCertificateEntry("authority", authority.certificate());
        Path file = folder.newFile().toPath();
        try (OutputStream out = Files.newOutputStream(file)) {
            store.store(out, new char[0]);
        }
        systemStore = System.getProperty(TRUST_STORE);
        System.setProperty(TRUST_STORE, file.toString());
        // Java's own refuses every name; this one compares it, as Android's does
        systemVerifier = HttpsURLConnection.getDefaultHostnameVerifier();
        HttpsURLConnection.setDefaultHostnameVerifier(OkHostnameVerifier.INSTANCE);
    }

    @After
    public void restore() {
        HttpsURLConnection.setDefaultHostnameVerifier(systemVerifier);
        if (systemStore == null) {
            System.clearProperty(TRUST_STORE);
        } else {
            System.setProperty(TRUST_STORE, systemStore);
        }
        server.close();
    }

    /** One request to a host that presents a certificate, by an app that has another or the same pinned, or none. */
    private void request(HeldCertificate presented, X509Certificate pinned, X509Certificate... intermediates)
            throws IOException {
        server.useHttps(new HandshakeCertificates.Builder().heldCertificate(presented, intermediates).build()
                .sslSocketFactory());
        server.enqueue(new MockResponse.Builder().build());
        server.start();
        NvHTTP http = new NvHTTP(new ComputerDetails.AddressTuple("127.0.0.1", NvHTTP.DEFAULT_HTTP_PORT),
                server.getPort(), null, pinned, new NoClientCertificate());
        Request request = new Request.Builder().url(http.getHttpsUrl(true)).build();
        try (Response response = http.getPinnedClient().newCall(request).execute()) {
            assertEquals(200, response.code());
        }
    }

    private void assertRefused(HeldCertificate presented, X509Certificate pinned) {
        assertThrows(SSLException.class, () -> request(presented, pinned));
        assertEquals(0, server.getRequestCount());
    }

    @Test
    public void pairedHost_isNotReplacedByOneTheSystemTrusts() {
        assertRefused(issued, selfSigned.certificate());
    }

    @Test
    public void sameKeyInACertificateOfTheAuthority_isNotThePinnedOne() {
        assertRefused(new HeldCertificate.Builder().addSubjectAlternativeName("127.0.0.1")
                .keyPair(selfSigned.keyPair()).signedBy(authority).build(), selfSigned.certificate());
    }

    @Test
    public void otherSelfSignedCertificate_isRefused() {
        assertRefused(new HeldCertificate.Builder().commonName("host").build(), selfSigned.certificate());
    }

    @Test
    public void pinnedCertificate_isAccepted() throws IOException {
        request(selfSigned, selfSigned.certificate());
    }

    @Test
    public void pinnedCertificateOfAnAuthority_isAccepted() throws IOException {
        request(issued, issued.certificate());
    }

    @Test
    public void pinnedCertificateWithAnIntermediate_isAccepted() throws IOException {
        HeldCertificate intermediate = new HeldCertificate.Builder()
                .certificateAuthority(0).signedBy(new HeldCertificate.Builder().certificateAuthority(1).build()).build();
        HeldCertificate host = new HeldCertificate.Builder().signedBy(intermediate).build();
        request(host, host.certificate(), intermediate.certificate());
    }

    @Test
    public void certificateRenewedWithTheSameKey_isAccepted() throws IOException {
        request(new HeldCertificate.Builder().commonName("host").serialNumber(2)
                .keyPair(selfSigned.keyPair()).build(), selfSigned.certificate());
    }

    @Test
    public void withoutAPinnedCertificate_theSystemDecides() throws IOException {
        request(issued, null);
    }

    @Test
    public void withoutAPinnedCertificate_theNameMustMatch() {
        assertRefused(new HeldCertificate.Builder().addSubjectAlternativeName("127.0.0.2").signedBy(authority).build(), null);
    }

    @Test
    public void withoutAPinnedCertificate_aSelfSignedOneIsRefused() {
        assertRefused(selfSigned, null);
    }

    private static class NoClientCertificate implements LimelightCryptoProvider {
        @Override
        public X509Certificate getClientCertificate() {
            return null;
        }

        @Override
        public PrivateKey getClientPrivateKey() {
            return null;
        }

        @Override
        public byte[] getPemEncodedClientCertificate() {
            return null;
        }

        @Override
        public byte[] getPemEncodedClientPrivateKey() {
            return null;
        }
    }
}
