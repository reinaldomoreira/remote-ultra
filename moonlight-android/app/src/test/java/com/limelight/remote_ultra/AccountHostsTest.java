package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.ComputerDetails.AddressTuple;

import org.junit.Test;

import java.security.cert.X509Certificate;
import java.util.List;

import okhttp3.tls.HeldCertificate;

/** What the account may do to the list of computers. */
public class AccountHostsTest {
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
        assertEquals(VPN, computer.remoteAddress);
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
}
