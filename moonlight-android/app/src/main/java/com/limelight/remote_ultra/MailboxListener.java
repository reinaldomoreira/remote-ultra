package com.limelight.remote_ultra;

import java.io.Closeable;
import java.io.IOException;
import java.net.ProtocolException;
import java.util.Arrays;
import java.util.Collections;
import java.util.Timer;
import java.util.TimerTask;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.FutureTask;
import java.util.concurrent.ThreadLocalRandom;
import java.util.concurrent.TimeUnit;
import java.util.function.BooleanSupplier;
import java.util.function.Function;

import okhttp3.Call;
import okhttp3.HttpUrl;
import okhttp3.OkHttpClient;
import okhttp3.Protocol;
import okhttp3.Request;
import okhttp3.Response;
import okio.Buffer;
import okio.BufferedSink;
import okio.BufferedSource;
import okio.ByteString;
import okio.Okio;
import okio.Socket;

/**
 * Answers what comes to the address of a secret, until it is closed. It connects again by itself. Not with the WebSocket of
 * OkHttp, which takes messages of any length into memory.
 */
final class MailboxListener implements Closeable {
    static final int BINARY = 2, CLOSE = 8, PING = 9, PONG = 10;
    static final int TAG_BYTES = 16;
    static final int MAX_FRAME = TAG_BYTES + AccountFormat.MAX_ENVELOPE;
    private static final int PING_INTERVAL_MS = 60_000;
    private static final int MAX_DELAY_MS = 5 * 60_000;
    private static final int CLOSE_REPLACED = 4000;

    /** How long to wait after a connection that ended. */
    static final class Backoff {
        private int delayMs = 1000;

        int waitMs(long lastedMs, int closeCode, double random) {
            if (closeCode == CLOSE_REPLACED) {
                return MAX_DELAY_MS;
            }
            if (lastedMs >= MAX_DELAY_MS) {
                delayMs = 1000;
            }
            int wait = delayMs + (int) (delayMs * random / 2);
            delayMs = Math.min(delayMs * 2, MAX_DELAY_MS);
            return wait;
        }
    }

    private final HttpUrl address;
    private final BooleanSupplier internet;
    private final Account.Loop loop;
    private final byte[] secret;
    private final Function<byte[], byte[]> answer;
    private final Runnable listening;
    private final OkHttpClient client = new OkHttpClient.Builder()
            .protocols(Collections.singletonList(Protocol.HTTP_1_1)) // HTTP/2 has no Upgrade
            .followRedirects(false)
            .followSslRedirects(false)
            .writeTimeout(PING_INTERVAL_MS, TimeUnit.MILLISECONDS) // it asks without reading the answers
            .build();
    private final CountDownLatch closed = new CountDownLatch(1);
    private final Timer pings = new Timer("Mailbox pings", true);
    private volatile Call call;
    private volatile boolean alive;
    private BufferedSink sink; // guarded by this

    MailboxListener(HttpUrl address, BooleanSupplier internet, Account.Loop loop, byte[] secret, Function<byte[], byte[]> answer, Runnable listening) {
        this.address = address;
        this.internet = internet;
        this.loop = loop;
        this.secret = secret.clone();
        this.answer = answer;
        this.listening = listening;
        Thread thread = new Thread(this::run, "Mailbox listener");
        thread.setDaemon(true);
        thread.start();
    }

    @Override
    public void close() {
        closed.countDown();
        pings.cancel();
        abort();
    }

    private boolean isClosed() {
        return closed.getCount() == 0;
    }

    private void abort() {
        Call now = call;
        if (now != null) {
            // Closing a TLS socket can write to it, which Android refuses on the main thread
            Thread thread = new Thread(now::cancel, "Mailbox close");
            thread.setDaemon(true);
            thread.start();
        }
    }

    private void run() {
        Backoff backoff = new Backoff();
        try {
            do {
                int closeCode = 0;
                long[] since = {0};
                if (internet.getAsBoolean()) { // the user may allow it again
                    try {
                        closeCode = connect(since);
                    } catch (IOException e) {
                        // it tries again
                    }
                }
                long lastedMs = since[0] == 0 ? 0 : TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - since[0]);
                if (closed.await(backoff.waitMs(lastedMs, closeCode, ThreadLocalRandom.current().nextDouble()), TimeUnit.MILLISECONDS)) {
                    break;
                }
            } while (!isClosed());
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        } finally {
            AccountCrypto.erase(secret);
        }
    }

    /** Until the connection ends. since: gets when it was made. Returns the code of the other side's CLOSE, or 0. */
    private int connect(long[] since) throws IOException, InterruptedException {
        String key = ByteString.of(AccountCrypto.random(16)).base64();
        Request request = new Request.Builder().url(MailboxClient.topicUrl(address, AccountFormat.topicOf(secret)))
                .header("Upgrade", "websocket").header("Connection", "Upgrade")
                .header("Sec-WebSocket-Version", "13").header("Sec-WebSocket-Key", key)
                .header("Authorization", "Bearer " + AccountFormat.hex(secret)).build();
        alive = true; // the timeouts of OkHttp end an attempt that hangs
        call = client.newCall(request);
        if (isClosed()) {
            return 0; // close() saw no call to cancel
        }
        TimerTask ping = null;
        try (Response response = call.execute()) {
            Socket socket = response.socket();
            String accept = ByteString.encodeUtf8(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").sha1().base64();
            if (socket == null || !accept.equals(response.header("Sec-WebSocket-Accept"))) {
                return 0;
            }
            BufferedSource source = Okio.buffer(socket.getSource());
            source.timeout().timeout(0, TimeUnit.MILLISECONDS); // the pings tell whether it is there
            synchronized (this) {
                sink = Okio.buffer(socket.getSink());
            }
            since[0] = System.nanoTime();
            ping = new TimerTask() {
                @Override
                public void run() {
                    ping();
                }
            };
            try {
                pings.schedule(ping, PING_INTERVAL_MS, PING_INTERVAL_MS);
            } catch (IllegalStateException e) {
                return 0; // closed
            }
            loop.post(() -> {
                if (!isClosed()) {
                    listening.run();
                }
            }, 0);
            return read(source);
        } finally {
            if (ping != null) {
                ping.cancel();
            }
            synchronized (this) {
                sink = null;
            }
            call.cancel();
        }
    }

    void ping() {
        if (!alive || !internet.getAsBoolean()) {
            abort();
            return;
        }
        alive = false;
        try {
            send(PING, new byte[0]);
        } catch (IOException e) {
            abort();
        }
    }

    /** RFC 6455, section 5.2 */
    private int read(BufferedSource source) throws IOException, InterruptedException {
        Buffer message = new Buffer(); // in fragments
        while (true) {
            int first = source.readByte() & 0xff;
            int second = source.readByte() & 0xff; // a server doesn't mask, so the highest bit is an error too
            int code = first & 0x0f;
            boolean last = (first & 0x80) != 0, control = code >= CLOSE;
            long length = second == 126 ? source.readShort() & 0xffff : second == 127 ? source.readLong() : second;
            if ((first & 0x70) != 0 || second > 127 || length < 0 || length > (control ? 125 : MAX_FRAME - message.size()) || (control && !last)) {
                throw new ProtocolException("Bad frame");
            }
            byte[] payload = source.readByteArray(length);
            if (code == PING) {
                send(PONG, payload);
            }
            else if (code == PONG) {
                alive = true;
            }
            else if (code == CLOSE) {
                return payload.length < 2 ? 0 : (payload[0] & 0xff) << 8 | (payload[1] & 0xff);
            }
            else if (code <= BINARY) { // text is none of the mailbox's, and drops itself as no envelope
                message.write(payload);
                if (last) {
                    receive(message.readByteArray());
                }
            }
            else {
                throw new ProtocolException("Unknown frame");
            }
        }
    }

    private void receive(byte[] message) throws IOException, InterruptedException {
        if (!internet.getAsBoolean()) {
            throw new IOException("Not allowed any more");
        }
        if (message.length <= TAG_BYTES) {
            return;
        }
        byte[] envelope = Arrays.copyOfRange(message, TAG_BYTES, message.length), given;
        FutureTask<byte[]> task = new FutureTask<>(() -> isClosed() ? null : answer.apply(envelope));
        loop.post(task, 0);
        try {
            given = task.get(); // one after the other: what the mailbox sends meanwhile waits in the socket
        } catch (ExecutionException e) {
            throw new IllegalStateException(e.getCause()); // a mistake of ours, not to be hidden
        }
        if (given != null) {
            send(BINARY, AccountCrypto.join(Arrays.copyOf(message, TAG_BYTES), given)); // in one frame: the mailbox may refuse fragments
        }
    }

    private synchronized void send(int code, byte[] payload) throws IOException {
        if (sink == null) {
            return;
        }
        int size = payload.length;
        sink.writeByte(0x80 | code);
        if (size < 126) {
            sink.writeByte(0x80 | size);
        }
        else if (size < 65536) {
            sink.writeByte(0x80 | 126).writeShort(size);
        }
        else {
            sink.writeByte(0x80 | 127).writeLong(size);
        }
        byte[] mask = AccountCrypto.random(4), masked = new byte[size];
        for (int i = 0; i < size; i++) {
            masked[i] = (byte) (payload[i] ^ mask[i % 4]);
        }
        sink.write(mask).write(masked).flush();
    }
}
