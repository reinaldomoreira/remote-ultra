package com.limelight.remote_ultra;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;

import mockwebserver3.Dispatcher;
import mockwebserver3.MockResponse;
import mockwebserver3.MockWebServer;
import mockwebserver3.RecordedRequest;
import okhttp3.Call;
import okhttp3.EventListener;
import okhttp3.OkHttpClient;
import okhttp3.tls.HandshakeCertificates;
import okhttp3.tls.HeldCertificate;
import okio.Buffer;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.Timeout;

/** The same cases as moonlight-qt/tests/remote_ultra/tst_clipboard.cpp, plus what a hostile host could answer. */
public class ClipboardWorkerTest {
    private static final byte[] RI_KEY = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    // The example of the host's and the desktop client's tests
    private static final String TOKEN = "afb541976b50dcdeef3dc361fc06629d485322f3f4fd417fbf63481a0725ad9f";

    @Rule
    public final Timeout timeout = Timeout.seconds(60);

    private final MockWebServer server = new MockWebServer(); // holds a request for which no answer is queued
    private final HeldCertificate authority = new HeldCertificate.Builder().certificateAuthority(0).build();
    private final HeldCertificate hostCert = new HeldCertificate.Builder()
            .addSubjectAlternativeName("localhost").signedBy(authority).build();
    private final CountDownLatch callFailed = new CountDownLatch(1);
    private final BlockingQueue<Object> events = new LinkedBlockingQueue<>();
    private final CountDownLatch end = new CountDownLatch(1);
    private ClipboardWorker worker;

    @Before
    public void start() throws IOException {
        server.useHttps(new HandshakeCertificates.Builder().heldCertificate(hostCert).build().sslSocketFactory());
        server.start();
        worker = worker(hostCert);
    }

    @After
    public void stop() {
        end.countDown();
        worker.stop();
        server.close();
    }

    /** Its client trusts every certificate of the authority, as the app trusts those of public ones. */
    private ClipboardWorker worker(HeldCertificate paired) {
        HandshakeCertificates trust = new HandshakeCertificates.Builder()
                .addTrustedCertificate(authority.certificate()).build();
        OkHttpClient client = new OkHttpClient.Builder()
                .sslSocketFactory(trust.sslSocketFactory(), trust.trustManager())
                .eventListener(new EventListener() {
                    @Override
                    public void callFailed(Call call, IOException e) {
                        callFailed.countDown();
                    }
                })
                .build();
        ClipboardWorker result = new ClipboardWorker(
                () -> new ClipboardWorker.Host(client, server.url("/"), paired.certificate()), RI_KEY,
                new ClipboardWorker.Listener() {
                    @Override
                    public void onReady() {
                        events.add("ready");
                    }

                    @Override
                    public void onReceived(ClipboardWorker.Item item, long arrivedAt) {
                        events.add(item);
                    }

                    @Override
                    public void onSent(long change) {
                        events.add(change);
                    }
                });
        result.retryMs = 1;
        return result;
    }

    private static MockResponse.Builder answer(int code) {
        return new MockResponse.Builder().code(code).addHeader("X-Remote-Ultra-Clipboard", "7");
    }

    private void enqueueItem(String type, byte[] body) {
        server.enqueue(answer(200).setHeader("X-Remote-Ultra-Clipboard", "8").addHeader("Content-Type", type)
                .body(new Buffer().write(body)).build());
    }

    private static ClipboardWorker.Item text(String text) {
        return new ClipboardWorker.Item(ClipboardWorker.TEXT_TYPE, text.getBytes(StandardCharsets.UTF_8));
    }

    private static byte[] pngHeader(int width, int height) {
        return ByteBuffer.allocate(24).put(new byte[] {(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n',
                0, 0, 0, 13, 'I', 'H', 'D', 'R'}).putInt(width).putInt(height).array();
    }

    private void becomeReady() throws InterruptedException {
        server.enqueue(answer(204).build());
        worker.start();
        assertEquals("ready", events.take());
        server.takeRequest(); // the probe
    }

    /** Takes every item; polls stay held until the end. */
    private void becomeReadyToSend() throws InterruptedException {
        server.setDispatcher(new Dispatcher() {
            @Override
            public MockResponse dispatch(RecordedRequest request) throws InterruptedException {
                if (request.getTarget().contains("after")) {
                    end.await();
                }
                return answer(204).build();
            }
        });
        worker.start();
        assertEquals("ready", events.take());
    }

    private RecordedRequest takePost() throws InterruptedException {
        RecordedRequest request;
        do {
            request = server.takeRequest();
        } while (!"POST".equals(request.getMethod()));
        return request;
    }

    @Test
    public void sessionToken_matchesTheContractVector() {
        assertEquals(TOKEN, ClipboardWorker.sessionToken(RI_KEY));
    }

    @Test
    public void pngLimit_isReadFromTheHeader() {
        assertTrue(ClipboardWorker.isPngWithinLimit(pngHeader(7680, 4320)));
        assertFalse("too many pixels", ClipboardWorker.isPngWithinLimit(pngHeader(6001, 6000)));
        assertFalse("overflowing size", ClipboardWorker.isPngWithinLimit(pngHeader(-1, -1)));
        assertFalse("no pixels", ClipboardWorker.isPngWithinLimit(pngHeader(0, 5)));
        assertFalse("truncated", ClipboardWorker.isPngWithinLimit(new byte[23]));
        assertFalse("not a PNG", ClipboardWorker.isPngWithinLimit(new byte[64]));
    }

    @Test
    public void newItem_isReceivedAndThePollGoesOnAfterIt() throws Exception {
        becomeReady();
        RecordedRequest poll = server.takeRequest();
        assertEquals("/remote-ultra/clipboard?after=7", poll.getTarget());
        assertEquals(TOKEN, poll.getHeaders().get("X-Remote-Ultra-Session"));

        enqueueItem("text/plain; charset=utf-8", "olá".getBytes(StandardCharsets.UTF_8));
        ClipboardWorker.Item item = (ClipboardWorker.Item) events.take();
        assertTrue(item.isText());
        assertArrayEquals("olá".getBytes(StandardCharsets.UTF_8), item.body());
        assertEquals("/remote-ultra/clipboard?after=8", server.takeRequest().getTarget());
    }

    @Test
    public void badItems_areSkipped() throws Exception {
        becomeReady();
        enqueueItem("image/png", pngHeader(60000, 60000));
        enqueueItem("text/html", "<b>".getBytes(StandardCharsets.UTF_8));
        enqueueItem("text/plain", new byte[0]);
        enqueueItem("image/png", pngHeader(1, 1));
        assertEquals("image/png", ((ClipboardWorker.Item) events.take()).type());
        assertTrue(events.isEmpty());
    }

    @Test
    public void pollWithoutNews_isRepeated() throws Exception {
        worker.idleTimeoutMs = 1000;
        becomeReady();
        assertEquals("/remote-ultra/clipboard?after=7", server.takeRequest().getTarget());
        assertEquals("/remote-ultra/clipboard?after=7", server.takeRequest().getTarget());
    }

    @Test
    public void hostWithoutClipboard_endsTheWorker() {
        for (MockResponse response : new MockResponse[] {
                new MockResponse.Builder().code(200).body("<root status_code=\"404\"/>").build(), // stock
                new MockResponse.Builder().code(404).build(),
                answer(501).build(), // no desktop
                answer(403).build(), // a guest with limited access
                new MockResponse.Builder().code(204).addHeader("X-Remote-Ultra-Clipboard", "none").build(),
        }) {
            server.enqueue(response);
            worker(hostCert).run(); // returns
        }
        assertEquals(5, server.getRequestCount());
        assertTrue(events.isEmpty());
    }

    @Test
    public void accessLostDuringTheStream_endsTheWorker() {
        server.enqueue(answer(204).build());
        server.enqueue(answer(403).build());
        worker.run();
        assertEquals("ready", events.poll());
        assertNull(events.poll());
    }

    @Test
    public void bodyOverTheLimit_endsTheWorkerWhateverItsLength() {
        server.enqueue(answer(204).build());
        server.enqueue(answer(200).addHeader("Content-Type", "text/plain")
                .chunkedBody(new Buffer().write(new byte[ClipboardWorker.MAX_BODY_BYTES + 1]), 1 << 20).build());
        worker.run();
        assertEquals("ready", events.poll());
        assertNull(events.poll());
    }

    @Test
    public void redirect_isNotFollowed() throws Exception {
        server.enqueue(answer(302).addHeader("Location", server.url("/elsewhere")).build());
        server.enqueue(answer(403).build());
        worker.run();
        assertEquals("/remote-ultra/clipboard", server.takeRequest().getTarget());
        assertEquals("/remote-ultra/clipboard", server.takeRequest().getTarget());
    }

    @Test
    public void requestToAuthenticate_isNotAnswered() throws Exception {
        server.enqueue(answer(401).addHeader("WWW-Authenticate", "Basic realm=\"x\"").build());
        server.enqueue(answer(403).build());
        worker.run();
        server.takeRequest();
        assertNull(server.takeRequest().getHeaders().get("Authorization"));
    }

    @Test
    public void certificateOfAnAuthority_isNotTakenForThePairedOne() throws Exception {
        worker = worker(new HeldCertificate.Builder().build());
        worker.start();
        callFailed.await();
        assertEquals(0, server.getRequestCount());
    }

    @Test
    public void sentItem_isReportedOnceTheHostHasIt() throws Exception {
        becomeReadyToSend();
        worker.send(() -> text("olá"), 42);
        assertEquals(42L, events.take());
        RecordedRequest request = takePost();
        assertEquals("text/plain; charset=utf-8", request.getHeaders().get("Content-Type"));
        assertEquals("olá", request.getBody().utf8());
    }

    @Test
    public void onlyTheLatestItem_isSent() throws Exception {
        becomeReadyToSend();
        CountDownLatch started = new CountDownLatch(1);
        CountDownLatch replaced = new CountDownLatch(1);
        worker.send(() -> {
            started.countDown();
            replaced.await();
            return text("old");
        }, 1);
        started.await();
        worker.send(() -> text("skipped"), 2);
        worker.send(() -> text("new"), 3);
        replaced.countDown();
        assertEquals(3L, events.take());
        assertEquals("new", takePost().getBody().utf8());
    }

    @Test
    public void itemOverTheLimit_isNotSent() throws Exception {
        becomeReadyToSend();
        CountDownLatch read = new CountDownLatch(1);
        worker.send(() -> {
            read.countDown();
            return new ClipboardWorker.Item(ClipboardWorker.TEXT_TYPE, new byte[ClipboardWorker.MAX_BODY_BYTES + 1]);
        }, 1);
        read.await();
        // The next one would replace it if it were still on its way, so it waits in line for the end of the first
        worker.send(() -> text("small"), 2);
        assertEquals(2L, events.take());
        assertEquals("small", takePost().getBody().utf8());
    }
}
