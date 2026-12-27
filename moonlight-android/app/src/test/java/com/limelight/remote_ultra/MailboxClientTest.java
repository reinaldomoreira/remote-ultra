package com.limelight.remote_ultra;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;

import org.junit.After;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.Timeout;

import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.Executors;

import mockwebserver3.MockResponse;
import mockwebserver3.MockWebServer;
import mockwebserver3.RecordedRequest;
import mockwebserver3.SocketEffect;
import okio.Buffer;

public class MailboxClientTest {
    private static final String TOPIC = "0123456789abcdef";

    /** One real thread, as the main one is. */
    static final class ThreadLoop implements Account.Loop {
        private final ScheduledExecutorService thread = Executors.newSingleThreadScheduledExecutor();

        @Override
        public void post(Runnable task, long delayMs) {
            thread.schedule(task, delayMs, TimeUnit.MILLISECONDS);
        }

        @Override
        public void inBackground(Runnable work) {
            new Thread(work).start();
        }

        void end() {
            thread.shutdownNow();
        }
    }

    private record Answer(int status, byte[] envelope) {}

    @Rule
    public final Timeout timeout = Timeout.seconds(60);

    private final ThreadLoop loop = new ThreadLoop();
    private final MockWebServer server = new MockWebServer();

    @After
    public void end() {
        loop.end();
        server.close();
    }

    private Answer post(boolean internet, MockResponse... responses) throws Exception {
        for (MockResponse response : responses) {
            server.enqueue(response);
        }
        server.start();
        BlockingQueue<Answer> answers = new LinkedBlockingQueue<>();
        new MailboxClient(server.url("/"), () -> internet, loop).post(TOPIC, new byte[] {1, 2}, (status, envelope) -> answers.add(new Answer(status, envelope)));
        return answers.take();
    }

    private static MockResponse answer(int status, int bytes) {
        return new MockResponse.Builder().code(status).body(new Buffer().write(new byte[bytes])).build();
    }

    @Test
    public void releaseBuild_ignoresTheMailboxOfATest() {
        assertNull(MailboxClient.address(false, () -> "http://127.0.0.1:8080", ""));
        assertEquals("mail.example", MailboxClient.address(false, () -> "http://127.0.0.1:8080", "https://mail.example").host());
        assertEquals("http://127.0.0.1:8080/", MailboxClient.address(true, () -> "http://127.0.0.1:8080", "https://mail.example").toString());
    }

    @Test
    public void mailboxOfATest_isOnThisDevice() {
        for (String other : new String[] {"", "http://127.0.0.1", "http://127.0.0.1:", "http://127.0.0.1:8080/", "http://127.0.0.1:8080@mail.example",
                "http://127.0.0.10:8080", "http://127.0.0.1.example:8080", "http://127x0.0.1:8080", "http://localhost:8080", "http://192.0.2.7:8080",
                "https://127.0.0.1:8080", "https://mail.example", " http://127.0.0.1:8080"}) {
            assertNull(other, MailboxClient.address(true, () -> other, ""));
        }
    }

    @Test
    public void onlyAnHttpsOrigin_isAMailbox() {
        assertEquals("https://mail.example:8443/v1/" + TOPIC, MailboxClient.topicUrl(MailboxClient.address("https://mail.example:8443"), TOPIC).toString());
        for (String other : new String[] {"", "http://mail.example", "https://mail.example/", "https://mail.example/a", "https://user@mail.example",
                "https://mail.example\n", "https://mail.example:99999", "http://127.0.0.1:80", "https://MAIL.example", "https://a?b", " https://a"}) {
            assertNull(other, MailboxClient.address(other));
        }
    }

    @Test
    public void envelope_goesToItsTopicWithoutAnyMark() throws Exception {
        Answer answer = post(true, answer(200, 5));

        assertEquals(200, answer.status);
        assertArrayEquals(new byte[5], answer.envelope);
        RecordedRequest request = server.takeRequest();
        assertEquals("POST /v1/" + TOPIC + " HTTP/1.1", request.getRequestLine());
        assertArrayEquals(new byte[] {1, 2}, request.getBody().toByteArray());
        assertEquals("application/octet-stream", request.getHeaders().get("Content-Type"));
        assertNull(request.getHeaders().get("Cookie"));
        assertNull(request.getHeaders().get("Authorization"));
    }

    @Test
    public void withoutTheUsersConsent_nothingIsSent() throws Exception {
        assertEquals(0, post(false).status);
        assertEquals(0, server.getRequestCount());
    }

    @Test
    public void connectionCutAfterTheRequest_mayHaveArrived() throws Exception {
        assertEquals(Account.Mailbox.UNANSWERED, post(true, new MockResponse.Builder().onResponseStart(new SocketEffect.CloseSocket(true, false, false)).build()).status);
    }

    @Test
    public void otherStatus_hasNoEnvelope() throws Exception {
        Answer answer = post(true, answer(404, 5));

        assertEquals(404, answer.status);
        assertNull(answer.envelope);
    }

    @Test
    public void timeToWait_isToldBeforeTheAnswer() throws Exception {
        for (String header : new String[] {"7", "Thu, 24 Dec 2026 00:00:00 GMT", "-1"}) {
            server.enqueue(new MockResponse.Builder().code(429).setHeader("Retry-After", header).build());
        }
        server.start();
        MailboxClient client = new MailboxClient(server.url("/"), () -> true, loop);
        BlockingQueue<Integer> told = new LinkedBlockingQueue<>();
        for (int expected : new int[] {7, 0, 0}) {
            client.post(TOPIC, new byte[1], new Account.Mailbox.Reply() {
                private int wait;

                @Override
                public void retryAfter(int seconds) {
                    wait = seconds;
                }

                @Override
                public void take(int status, byte[] envelope) {
                    told.add(wait);
                }
            });
            assertEquals(expected, (int) told.take());
        }
    }

    @Test
    public void redirect_isNotFollowed() throws Exception {
        assertEquals(307, post(true, new MockResponse.Builder().code(307).setHeader("Location", "/elsewhere").build()).status);
        assertEquals(1, server.getRequestCount());
    }

    @Test
    public void questionForALogin_getsNone() throws Exception {
        assertEquals(401, post(true, new MockResponse.Builder().code(401).setHeader("WWW-Authenticate", "Basic realm=\"x\"").build()).status);
        assertEquals(1, server.getRequestCount());
    }

    @Test
    public void longestEnvelope_isTaken() throws Exception {
        assertEquals(AccountFormat.MAX_ENVELOPE, post(true, answer(200, AccountFormat.MAX_ENVELOPE)).envelope.length);
    }

    @Test
    public void longerAnswer_isRefused() throws Exception {
        Answer answer = post(true, answer(200, AccountFormat.MAX_ENVELOPE + 1));

        assertEquals(0, answer.status);
        assertNull(answer.envelope);
    }

    @Test
    public void unreachableMailbox_gotNothing() throws Exception {
        MockWebServer gone = new MockWebServer();
        gone.start();
        MailboxClient client = new MailboxClient(gone.url("/"), () -> true, loop);
        gone.close();
        BlockingQueue<Answer> answers = new LinkedBlockingQueue<>();

        client.post(TOPIC, new byte[1], (status, envelope) -> answers.add(new Answer(status, envelope)));

        Answer answer = answers.take();
        assertNotNull(answer);
        assertEquals(Account.Mailbox.UNSENT, answer.status);
    }
}
