package com.limelight.remote_ultra;

import com.limelight.LimeLog;

import java.io.IOException;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.security.cert.X509Certificate;
import java.util.Arrays;
import java.util.concurrent.Callable;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.Supplier;

import javax.net.ssl.SSLPeerUnverifiedException;

import okhttp3.Call;
import okhttp3.Dispatcher;
import okhttp3.HttpUrl;
import okhttp3.MediaType;
import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.RequestBody;
import okhttp3.Response;
import okio.BufferedSource;

/**
 * Exchanges clipboard items with the host over its paired HTTPS server, with the protocol and limits of the desktop
 * client (moonlight-qt/app/remote_ultra/clipboardworker.cpp). Never touches the clipboard and needs no Android class.
 */
final class ClipboardWorker {
    static final int MAX_BODY_BYTES = 16 * 1024 * 1024;
    static final long MAX_PIXELS = 36_000_000; // above 8K
    static final String TEXT_TYPE = "text/plain; charset=utf-8";
    static final String PNG_TYPE = "image/png";

    private static final String SEQ_HEADER = "X-Remote-Ultra-Clipboard";
    // Signature, IHDR length and name; width and height follow
    private static final byte[] PNG_START = {
            (byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};

    record Item(String type, byte[] body) {
        boolean isText() {
            return type.startsWith("text/plain");
        }
    }

    /** client: gives a new one each time. cert: the one the host was paired with; no other is accepted. */
    record Host(Supplier<OkHttpClient> client, HttpUrl url, X509Certificate cert) {}

    /** All of these run on the worker's threads. */
    interface Listener {
        /** The host shares its clipboard. */
        void onReady();

        /** arrivedAt: when the host announced it, before the content was downloaded. */
        void onReceived(Item item, long arrivedAt);

        /** The host has the item sent with this number. */
        void onSent(long change);
    }

    // Changed only by the tests
    int retryMs = 5000;
    int idleTimeoutMs = 60000;

    private final Callable<Host> connect;
    private final String token;
    private final Listener listener;
    private final CountDownLatch stopped = new CountDownLatch(1);
    private final Dispatcher dispatcher = new Dispatcher(); // knows the calls to cancel
    // One thread, so that an app that never delivers its image can't pile them up.
    // shortcut: such an app stops our sending until the stream ends, give the read a deadline if one turns up
    final ThreadPoolExecutor sender = new ThreadPoolExecutor(0, 1, 1, TimeUnit.SECONDS,
            new LinkedBlockingQueue<>(), new ThreadPoolExecutor.DiscardPolicy());
    private final AtomicInteger sends = new AtomicInteger();
    private volatile Call post;
    private volatile Host host;

    ClipboardWorker(Callable<Host> connect, byte[] riKey, Listener listener) {
        this.connect = connect;
        this.token = sessionToken(riKey);
        this.listener = listener;
    }

    /** Ties the requests to one stream. riKey: the 16 bytes of its remote input key. */
    static String sessionToken(byte[] riKey) {
        try {
            MessageDigest sha256 = MessageDigest.getInstance("SHA-256");
            sha256.update("remote-ultra-clipboard-v1".getBytes(StandardCharsets.UTF_8));
            StringBuilder token = new StringBuilder();
            for (byte b : sha256.digest(riKey)) {
                token.append(Character.forDigit((b >> 4) & 0xf, 16)).append(Character.forDigit(b & 0xf, 16));
            }
            return token.toString();
        } catch (NoSuchAlgorithmException e) {
            throw new RuntimeException(e);
        }
    }

    /** Reads the size from the header, before anything decodes the image. */
    static boolean isPngWithinLimit(byte[] body) {
        if (body.length < 24 || !Arrays.equals(Arrays.copyOf(body, PNG_START.length), PNG_START)) {
            return false;
        }
        ByteBuffer png = ByteBuffer.wrap(body);
        long pixels = (png.getInt(16) & 0xffffffffL) * (png.getInt(20) & 0xffffffffL);
        return pixels > 0 && pixels <= MAX_PIXELS;
    }

    /**
     * The size to decode an image at so that it has at most that many pixels, with its proportions. Above MAX_PIXELS it is
     * at most the first whole fraction below: Android then skips pixels while it decodes and never holds the full image.
     */
    static int[] fit(int width, int height, long pixels) {
        double all = (double) width * height;
        int fraction = 1;
        while (all / fraction / fraction > MAX_PIXELS) {
            fraction++;
        }
        double scale = Math.min(1.0 / fraction, Math.sqrt(pixels / all));
        return new int[] {Math.max(1, (int) (width * scale)), Math.max(1, (int) (height * scale))};
    }

    /** How many pixels to try next when that many made a PNG over the limit. A fifth less, as smaller images compress worse. */
    static long fewerPixels(long pixels, long pngBytes) {
        return (long) (pixels * 0.8 * MAX_BODY_BYTES / pngBytes);
    }

    void start() {
        new Thread(this::run, "Clipboard").start();
    }

    /** Ends at once and for good; may be called from any thread. */
    void stop() {
        stopped.countDown();
        dispatcher.cancelAll();
        sender.shutdownNow();
    }

    /** Sends what content returns, unless a newer item comes first. Content runs on a thread of its own; null sends nothing. */
    void send(Callable<Item> content, long change) {
        int number = sends.incrementAndGet();
        Call previous = post;
        if (previous != null) {
            previous.cancel();
        }
        sender.getQueue().clear();

        sender.execute(() -> {
            if (number != sends.get()) {
                return;
            }
            try {
                Item item = content.call();
                if (item == null || item.body.length == 0 || item.body.length > MAX_BODY_BYTES) {
                    LimeLog.warning("Clipboard item is empty or over the size limit, not sent");
                    return;
                }
                Call call = call(request(null)
                        .post(RequestBody.create(item.body, MediaType.get(item.type))).build());
                post = call;
                if (number != sends.get() || isStopped()) {
                    return;
                }
                try (Response response = call.execute()) {
                    if (response.code() == 204) {
                        listener.onSent(change);
                    } else {
                        LimeLog.warning("Host refused the clipboard item: " + response.code());
                    }
                }
            } catch (Exception | OutOfMemoryError e) {
                // Only the kind: the message could name what was copied
                LimeLog.warning("Clipboard item not sent: " + e.getClass().getSimpleName());
            }
        });
    }

    /** Returns when the stream ends or the host does not share its clipboard. */
    void run() {
        long seq = -1; // unknown: the first request learns it, so that nothing older than this stream is delivered
        try {
            do {
                try {
                    if (host == null) {
                        host = connect.call();
                    }
                    // Straight on to the next poll after an answer or a minute without news; anything else waits
                    long next;
                    while (!isStopped() && (next = poll(seq)) >= 0) {
                        seq = next;
                    }
                } catch (SSLPeerUnverifiedException e) {
                    LimeLog.warning("Not the paired host, clipboard not shared");
                    stop();
                } catch (Exception | OutOfMemoryError e) {
                    LimeLog.info("Clipboard: " + e.getClass().getSimpleName());
                }
            } while (!stopped.await(retryMs, TimeUnit.MILLISECONDS));
        } catch (InterruptedException e) {
            stop();
        }
    }

    boolean isStopped() {
        return stopped.getCount() == 0;
    }

    // For one request each: the host refuses to resume a TLS session, which a second connection of one client would try
    private Call call(Request request) {
        return host.client.get().newBuilder()
                .dispatcher(dispatcher)
                .readTimeout(idleTimeoutMs, TimeUnit.MILLISECONDS)
                .followRedirects(false)
                // The client also accepts a certificate that a public CA issued for the address. Here only the
                // paired one will do. Asked for every connection, before anything is sent. Not Handshake.peerCertificates():
                // OkHttp empties that for a self-signed certificate.
                .hostnameVerifier((name, session) -> {
                    try {
                        return session.getPeerCertificates()[0].equals(host.cert);
                    } catch (SSLPeerUnverifiedException e) {
                        return false;
                    }
                })
                .build()
                .newCall(request);
    }

    private Request.Builder request(String query) {
        return new Request.Builder()
                .url(host.url.newBuilder().encodedPath("/remote-ultra/clipboard").query(query).build())
                .header("X-Remote-Ultra-Session", token);
    }

    /** The number to ask with next, or -1 to wait first. */
    private long poll(long seq) throws IOException {
        try (Response response = call(request(seq < 0 ? null : "after=" + seq).build()).execute()) {
            long arrivedAt = System.currentTimeMillis();
            long hostSeq = parseSeq(response.header(SEQ_HEADER));
            // Stock hosts lack the header, 501 is a host without a desktop clipboard, 403 a guest who may not use it
            // or the end of the stream
            if (hostSeq < 0 || response.code() == 501 || response.code() == 403) {
                LimeLog.info("Host does not share its clipboard");
                stop();
                return -1;
            }
            if (seq < 0 && response.code() == 204) {
                LimeLog.info("Sharing the clipboard with the host");
                listener.onReady();
                return hostSeq;
            }
            if (seq < 0 || response.code() != 200) {
                return -1;
            }

            // Counted while it arrives, whatever length was announced
            BufferedSource source = response.body().source();
            if (source.request(MAX_BODY_BYTES + 1L)) {
                LimeLog.warning("Host sent a clipboard item over the size limit");
                stop();
                return -1;
            }
            try {
                Item item = new Item(response.header("Content-Type", ""), source.readByteArray());
                if (!isStopped() && item.body.length > 0 &&
                        (item.isText() || (item.type.equals(PNG_TYPE) && isPngWithinLimit(item.body)))) {
                    listener.onReceived(item, arrivedAt);
                }
            } catch (OutOfMemoryError e) {
                // Skipped: asking again would only download it again
                LimeLog.warning("Not enough memory for the clipboard item");
            }
            return hostSeq;
        } catch (SocketTimeoutException e) {
            return seq; // nothing new on the host for idleTimeoutMs
        }
    }

    private static long parseSeq(String header) {
        try {
            return header == null ? -1 : Long.parseLong(header);
        } catch (NumberFormatException e) {
            return -1;
        }
    }
}
