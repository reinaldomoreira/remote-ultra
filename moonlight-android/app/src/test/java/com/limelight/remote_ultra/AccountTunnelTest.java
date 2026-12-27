package com.limelight.remote_ultra;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import com.limelight.nvstream.http.ComputerDetails.AddressTuple;
import com.limelight.remote_ultra.AccountFormat.Address;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.Timeout;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Deque;
import java.util.List;

/** The life of a tunnel, without its library. */
public class AccountTunnelTest {
    @Rule
    public final Timeout timeout = Timeout.seconds(60);

    private static final int WAITING = 0, PROBING = 1, SILENT = 2 << 8;
    private static final AddressTuple HTTP = new AddressTuple("127.0.0.1", 50001);

    private final List<String> calls = new ArrayList<>();
    private final Deque<Integer> states = new ArrayDeque<>(); // the last one stays
    private final byte[] send = new byte[32], receive = new byte[32];
    private String[] candidates = {"203.0.113.7 51234", "2001:db8:1::7 51235"};
    private long handle = 7;
    private boolean answers = true;
    private int checks = Integer.MAX_VALUE; // until nobody wants it
    private boolean noPath;

    private final Tunnel.Engine engine = new Tunnel.Engine() {
        @Override
        public long create(String[] stunIps, int[] stunPorts, boolean test) {
            assertTrue(test); // so no name was looked up
            assertEquals(0, stunIps.length);
            calls.add("create");
            return handle;
        }

        @Override
        public String[] candidates(long tunnel) {
            return candidates;
        }

        @Override
        public int[] ports(long tunnel) {
            return new int[] {50001, 50002, 50003, 50004, 50005, 50006};
        }

        @Override
        public void start(long tunnel, byte[] send, byte[] receive, String[] peerIps, int[] peerPorts) {
            assertEquals(1, send[0]);
            assertEquals(2, receive[0]);
            calls.add("start " + peerIps[0] + " " + peerPorts[0]);
        }

        @Override
        public int state(long tunnel) {
            return states.size() > 1 ? states.remove() : states.element();
        }

        @Override
        public void close(long tunnel) {
            assertEquals(handle, tunnel);
            calls.add("close");
        }
    };

    private final Tunnel tunnel = new Tunnel(engine, "", true, new Tunnel.Owner() {
        @Override
        public boolean wanted() {
            return checks-- > 0;
        }

        @Override
        public void ready(Tunnel tunnel) {
            assertEquals(new Address("203.0.113.7", 51234), tunnel.candidates().get(0));
            assertEquals(new Address("2001:db8:1::7", 51235), tunnel.candidates().get(1));
            if (answers) {
                tunnel.start(send, receive, List.of(new Address("198.51.100.9", 40000)));
            }
            else {
                tunnel.cancel();
            }
        }

        @Override
        public void opened(AddressTuple address) {
            assertTrue(Tunnel.owns(address));
            calls.add("opened " + address);
        }

        @Override
        public void ended(Tunnel tunnel, boolean noPath) {
            assertFalse(Tunnel.owns(HTTP));
            AccountTunnelTest.this.noPath = noPath;
            calls.add("ended");
        }
    }) {
        @Override
        void pause(long ms) {}
    };

    private void run(Integer... states) {
        this.states.addAll(Arrays.asList(states));
        send[0] = 1;
        receive[0] = 2;
        tunnel.run();
    }

    @Test
    public void tunnelThatOpens_givesItsAddressUntilItEnds() {
        run(WAITING, PROBING, Tunnel.OPEN, Tunnel.OPEN, Tunnel.ENDED | SILENT);

        assertEquals(List.of("create", "start 198.51.100.9 40000", "opened 127.0.0.1:50001", "close", "ended"), calls);
        assertEquals(HTTP, tunnel.address());
        assertFalse(noPath);
    }

    @Test
    public void keys_areErasedOnceTheLibraryHasThem() {
        run(Tunnel.ENDED | SILENT);

        assertArrayEquals(new byte[32], send);
        assertArrayEquals(new byte[32], receive);
    }

    @Test
    public void networksWithoutAPath_areTold() {
        run(PROBING, Tunnel.ENDED | Tunnel.NO_PATH << 8);

        assertTrue(noPath);
        assertNull(tunnel.address());
        assertEquals(List.of("create", "start 198.51.100.9 40000", "close", "ended"), calls);
    }

    @Test
    public void networkWithoutAPublicAddress_isToldWithoutAskingTheComputer() {
        candidates = new String[0];
        run();

        assertTrue(noPath);
        assertEquals(List.of("create", "close", "ended"), calls);
    }

    @Test
    public void appInTheBackground_closesTheTunnel() {
        checks = 3;
        run(Tunnel.OPEN);

        assertEquals(List.of("create", "start 198.51.100.9 40000", "opened 127.0.0.1:50001", "close", "ended"), calls);
        assertFalse(noPath);
    }

    @Test
    public void computerThatOffersNone_endsIt() {
        answers = false;
        run();

        assertEquals(List.of("create", "close", "ended"), calls);
        assertFalse(noPath);
    }

    @Test
    public void answerAfterTheEnd_isErased() {
        answers = false;
        run();
        tunnel.start(send, receive, List.of());

        assertArrayEquals(new byte[32], send);
        assertArrayEquals(new byte[32], receive);
    }

    @Test
    public void libraryThatFails_closesNothing() {
        handle = 0;
        run();

        assertEquals(List.of("create", "ended"), calls);
    }
}
