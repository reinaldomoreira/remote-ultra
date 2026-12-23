package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;

import com.limelight.computers.ComputerDatabaseManager;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.mdns.MdnsComputer;
import com.limelight.nvstream.mdns.MdnsDiscoveryAgent;
import com.limelight.nvstream.mdns.MdnsDiscoveryListener;
import com.limelight.nvstream.wol.WakeOnLanSender;

import java.io.IOException;
import java.net.Inet4Address;
import java.net.Inet6Address;
import java.net.InetAddress;

import org.json.JSONException;
import org.json.JSONObject;
import org.junit.Test;

/** Addresses of a computer that were saved, or announced in the local network. */
public class AddressTest {
    private static ComputerDetails.AddressTuple load(String port) throws JSONException {
        return ComputerDatabaseManager.tupleFromJson(
                new JSONObject("{\"local\":{\"address\":\"192.0.2.1\",\"port\":" + port + "}}"), "local");
    }

    @Test
    public void savedAddress_isLoaded() throws JSONException {
        assertEquals(new ComputerDetails.AddressTuple("192.0.2.1", 47989), load("47989"));
    }

    @Test
    public void savedPortThatIsNone_leavesNoAddress() throws JSONException {
        assertNull(load("-1"));
    }

    @Test
    public void savedPortThatIsNoNumber_leavesNoAddress() throws JSONException {
        assertNull(load("\"x\""));
    }

    @Test
    public void computerWithAPortNearTheHighest_isWoken() {
        ComputerDetails computer = new ComputerDetails();
        computer.macAddress = "00:00:00:00:00:00";
        computer.localAddress = new ComputerDetails.AddressTuple("127.0.0.1", 65535);
        try {
            WakeOnLanSender.sendWolPacket(computer);
        } catch (IOException ignored) {
            // This machine has no network
        }
    }

    private static class Agent extends MdnsDiscoveryAgent {
        Agent() {
            super(new MdnsDiscoveryListener() {
                @Override
                public void notifyComputerAdded(MdnsComputer computer) {}

                @Override
                public void notifyDiscoveryFailure(Exception e) {}
            });
        }

        int computersAnnouncedWith(int port) throws Exception {
            reportNewComputer("office", port, new Inet4Address[] { (Inet4Address) InetAddress.getByName("192.0.2.1") },
                    new Inet6Address[0]);
            return getComputerSet().size();
        }

        @Override
        public void startDiscovery(int discoveryIntervalMs) {}

        @Override
        public void stopDiscovery() {}
    }

    @Test
    public void announcedComputer_isFound() throws Exception {
        assertEquals(1, new Agent().computersAnnouncedWith(47989));
    }

    @Test
    public void computerAnnouncedWithoutAPort_isIgnored() throws Exception {
        assertEquals(0, new Agent().computersAnnouncedWith(0));
    }
}
