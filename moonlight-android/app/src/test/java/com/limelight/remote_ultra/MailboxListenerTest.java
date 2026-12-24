package com.limelight.remote_ultra;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.Timeout;

import java.io.DataInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.Semaphore;

import okhttp3.HttpUrl;
import okio.ByteString;

/** The listener against a server that a test writes byte by byte. */
public class MailboxListenerTest {
    private static final byte[] SECRET = new byte[32];
    private static final byte[] TAG = "sixteen bytes ..".getBytes(StandardCharsets.UTF_8);

    /** The server's end of one connection. */
    private static final class Peer implements AutoCloseable {
        final Socket socket;
        final DataInputStream in;
        final OutputStream out;
        final String head;

        Peer(Socket socket, boolean accepts) throws IOException {
            this.socket = socket;
            in = new DataInputStream(socket.getInputStream());
            out = socket.getOutputStream();
            StringBuilder read = new StringBuilder();
            while (read.indexOf("\r\n\r\n") < 0) {
                read.append((char) in.readUnsignedByte());
            }
            head = read.toString();
            String key = accepts ? header("Sec-WebSocket-Key") : "another";
            out.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                    ByteString.encodeUtf8(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").sha1().base64() + "\r\n\r\n").getBytes(StandardCharsets.UTF_8));
        }

        String header(String name) {
            for (String line : head.split("\r\n")) {
                if (line.startsWith(name + ": ")) {
                    return line.substring(name.length() + 2);
                }
            }
            return "";
        }

        /** first: with the bit of the last fragment. */
        void send(int first, byte[] payload) throws IOException {
            byte[] head = payload.length < 126 ? new byte[] {(byte) first, (byte) payload.length}
                    : payload.length < 65536 ? new byte[] {(byte) first, 126, (byte) (payload.length >> 8), (byte) payload.length}
                    : new byte[] {(byte) first, 127, 0, 0, 0, 0, 0, (byte) (payload.length >> 16), (byte) (payload.length >> 8), (byte) payload.length};
            out.write(AccountCrypto.join(head, payload));
        }

        /** The next frame, which has to be whole and masked: its code and the payload. */
        byte[] receive(int code) throws IOException {
            assertEquals(0x80 | code, in.readUnsignedByte());
            int size = in.readUnsignedByte();
            assertTrue("masked", size >= 0x80);
            size &= 0x7f;
            size = size == 126 ? in.readUnsignedShort() : size == 127 ? (int) in.readLong() : size;
            byte[] mask = new byte[4], payload = new byte[size];
            in.readFully(mask);
            in.readFully(payload);
            for (int i = 0; i < size; i++) {
                payload[i] ^= mask[i % 4];
            }
            return payload;
        }

        boolean isClosed() throws IOException {
            try {
                return in.read() == -1;
            } catch (java.net.SocketException e) {
                return true; // it had not read all
            }
        }

        @Override
        public void close() throws IOException {
            socket.close();
        }
    }

    @Rule
    public final Timeout timeout = Timeout.seconds(60);

    private final MailboxClientTest.ThreadLoop loop = new MailboxClientTest.ThreadLoop();
    private final Semaphore listening = new Semaphore(0);
    private final List<byte[]> asked = new ArrayList<>(); // on the loop
    private volatile boolean internet = true;
    private ServerSocket server;
    private MailboxListener listener;

    @Before
    public void start() throws IOException {
        server = new ServerSocket(0, 5, InetAddress.getByName("127.0.0.1"));
    }

    @After
    public void end() throws IOException {
        if (listener != null) {
            listener.close();
        }
        loop.end();
        server.close();
    }

    private void listen() {
        listener = new MailboxListener(HttpUrl.get("http://127.0.0.1:" + server.getLocalPort()), () -> internet, loop, SECRET, envelope -> {
            asked.add(envelope);
            return envelope.length == 1 ? null : envelope;
        }, listening::release);
    }

    private Peer connected() throws Exception {
        listen();
        Peer peer = new Peer(server.accept(), true);
        listening.acquire();
        return peer;
    }

    private static byte[] tagged(byte... envelope) {
        return AccountCrypto.join(TAG, envelope);
    }

    @Test
    public void listener_provesItsSecret() throws Exception {
        try (Peer peer = connected()) {
            assertTrue(peer.head.startsWith("GET /v1/" + AccountFormat.topicOf(SECRET) + " HTTP/1.1\r\n"));
            assertEquals("Bearer " + "00".repeat(32), peer.header("Authorization"));
            assertEquals("13", peer.header("Sec-WebSocket-Version"));
            assertEquals("", peer.header("Cookie"));
        }
    }

    @Test
    public void envelope_isAnsweredWithItsTag() throws Exception {
        try (Peer peer = connected()) {
            peer.send(0x82, tagged((byte) 1)); // gets no answer
            peer.send(0x82, TAG); // no envelope at all
            peer.send(0x82, tagged((byte) 1, (byte) 2));

            assertArrayEquals(tagged((byte) 1, (byte) 2), peer.receive(MailboxListener.BINARY));
        }
    }

    @Test
    public void longestEnvelope_isAnsweredInOneFrame() throws Exception {
        try (Peer peer = connected()) {
            byte[] message = AccountCrypto.join(TAG, new byte[AccountFormat.MAX_ENVELOPE]);
            peer.send(0x82, message);

            assertArrayEquals(message, peer.receive(MailboxListener.BINARY));
        }
    }

    @Test
    public void fragments_makeOneMessage() throws Exception {
        try (Peer peer = connected()) {
            byte[] message = tagged((byte) 1, (byte) 2, (byte) 3);
            peer.send(0x02, Arrays.copyOf(message, 10));
            peer.send(0x89, new byte[] {7}); // a ping may come between them
            peer.send(0x80, Arrays.copyOfRange(message, 10, message.length));

            assertArrayEquals(new byte[] {7}, peer.receive(MailboxListener.PONG));
            assertArrayEquals(message, peer.receive(MailboxListener.BINARY));
        }
    }

    @Test
    public void badFrame_endsTheConnection() throws Exception {
        byte[][] frames = {
                {(byte) 0xc2, 1, 0}, // a reserved bit
                {(byte) 0x82, (byte) 0x81, 0, 0, 0, 0, 0}, // masked
                {(byte) 0x89, 126, 0, (byte) 200}, // a long ping
                {0x09, 0}, // a ping in fragments
                {(byte) 0x83, 0}, // an unknown code
                {(byte) 0x82, 127, 0, 0, 0, 0, 0, 3, 0, 17}, // one byte more than an envelope with its tag
                {(byte) 0x82, 127, -1, -1, -1, -1, -1, -1, -1, -1}};
        for (byte[] frame : frames) {
            try (Peer peer = connected()) {
                peer.out.write(frame);

                assertTrue(Arrays.toString(frame), peer.isClosed());
            }
            listener.close();
        }
    }

    @Test
    public void fragmentsTogetherTooLong_endTheConnection() throws Exception {
        try (Peer peer = connected()) {
            peer.send(0x02, new byte[MailboxListener.MAX_FRAME]);
            peer.send(0x80, new byte[1]);

            assertTrue(peer.isClosed());
        }
    }

    @Test
    public void serverThatDoesntProveTheKey_isNotListenedTo() throws Exception {
        listen();
        try (Peer peer = new Peer(server.accept(), false)) {
            assertTrue(peer.isClosed());
        }
        assertEquals(0, listening.availablePermits());
    }

    @Test
    public void lostConnection_isMadeAgain() throws Exception {
        connected().close();

        try (Peer again = new Peer(server.accept(), true)) {
            listening.acquire();
            again.send(0x82, tagged((byte) 1, (byte) 2));
            assertArrayEquals(tagged((byte) 1, (byte) 2), again.receive(MailboxListener.BINARY));
        }
    }

    @Test
    public void silentServer_isGivenUpAtTheSecondPing() throws Exception {
        try (Peer peer = connected()) {
            listener.ping();
            peer.receive(MailboxListener.PING);
            peer.send(0x8a, new byte[0]);
            peer.send(0x89, new byte[0]);
            peer.receive(MailboxListener.PONG); // so it has read that answer
            listener.ping();
            peer.receive(MailboxListener.PING);

            listener.ping();

            assertTrue(peer.isClosed());
        }
    }

    @Test
    public void withoutTheUsersConsent_theConnectionEnds() throws Exception {
        try (Peer peer = connected()) {
            internet = false;
            peer.send(0x82, tagged((byte) 1, (byte) 2));

            assertTrue(peer.isClosed());
        }
        loop.end();
        assertTrue(asked.isEmpty());
    }

    @Test
    public void closedListener_hangsUp() throws Exception {
        try (Peer peer = connected()) {
            listener.close();

            assertTrue(peer.isClosed());
        }
    }

    @Test
    public void waits_growUntilAConnectionLasts() {
        MailboxListener.Backoff backoff = new MailboxListener.Backoff();

        assertEquals(1000, backoff.waitMs(0, 0, 0));
        assertEquals(2500, backoff.waitMs(0, 0, 0.5));
        assertEquals(300_000, backoff.waitMs(0, 4000, 0)); // another device took the address
        assertEquals(4000, backoff.waitMs(299_999, 0, 0));
        assertEquals(1000, backoff.waitMs(300_000, 0, 0));
        for (int i = 0; i < 20; i++) {
            backoff.waitMs(0, 0, 0);
        }
        assertEquals(450_000, backoff.waitMs(0, 0, 1));
    }
}
