package com.limelight.remote_ultra;

import java.io.Closeable;
import java.io.IOException;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.BooleanSupplier;
import java.util.function.Function;
import java.util.function.Supplier;
import java.util.regex.Pattern;

import okhttp3.Call;
import okhttp3.Callback;
import okhttp3.Dispatcher;
import okhttp3.HttpUrl;
import okhttp3.MediaType;
import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.RequestBody;
import okhttp3.Response;
import okio.BufferedSink;
import okio.BufferedSource;

/** The mailbox of docs/account-format.md, section 7. Nothing is sent while the user doesn't allow contact with the internet. */
final class MailboxClient implements Account.Mailbox {
    private static final Pattern ORIGIN = Pattern.compile("https://[a-z0-9.-]+(:[0-9]{1,5})?");
    private static final Pattern TEST_ORIGIN = Pattern.compile("http://127\\.0\\.0\\.1:[0-9]{1,5}");
    private static final MediaType ENVELOPE = MediaType.get("application/octet-stream");

    private final HttpUrl address;
    private final BooleanSupplier internet;
    private final Account.Loop loop;
    private final OkHttpClient client;

    /** Null while this product has no mailbox. */
    static HttpUrl address(String ours) {
        return ORIGIN.matcher(ours).matches() ? HttpUrl.parse(ours) : null;
    }

    /** debug: whether this build may use the mailbox of a test. ofTest: its address, which only counts if it is on this device. */
    static HttpUrl address(boolean debug, Supplier<String> ofTest, String ours) {
        String test = debug ? ofTest.get() : "";
        return TEST_ORIGIN.matcher(test).matches() ? HttpUrl.parse(test) : address(ours);
    }

    MailboxClient(HttpUrl address, BooleanSupplier internet, Account.Loop loop) {
        this.address = address;
        this.internet = internet;
        this.loop = loop;
        Dispatcher dispatcher = new Dispatcher();
        dispatcher.setMaxRequestsPerHost(dispatcher.getMaxRequests()); // one for each computer of the account, and none may wait for another
        client = new OkHttpClient.Builder()
                .dispatcher(dispatcher)
                .followRedirects(false) // it can't send this app elsewhere
                .followSslRedirects(false)
                .readTimeout(0, TimeUnit.MILLISECONDS)
                .callTimeout(20, TimeUnit.SECONDS) // the mailbox itself waits 10 s for a listener
                .build();
    }

    @Override
    public void post(String topic, byte[] envelope, Reply reply) {
        if (!internet.getAsBoolean()) {
            loop.post(() -> reply.take(0, null), 0);
            return;
        }
        AtomicBoolean sent = new AtomicBoolean();
        RequestBody body = new RequestBody() {
            @Override
            public MediaType contentType() {
                return ENVELOPE;
            }

            @Override
            public long contentLength() {
                return envelope.length;
            }

            @Override
            public void writeTo(BufferedSink sink) throws IOException {
                sent.set(true);
                sink.write(envelope);
            }
        };
        Request request = new Request.Builder().url(topicUrl(address, topic)).post(body).build();
        client.newCall(request).enqueue(new Callback() {
            @Override
            public void onFailure(Call call, IOException e) {
                loop.post(() -> reply.take(sent.get() ? UNANSWERED : UNSENT, null), 0);
            }

            @Override
            public void onResponse(Call call, Response response) {
                byte[] answer = null;
                int status = response.code();
                try (response) {
                    if (status == 200) {
                        BufferedSource body = response.body().source();
                        if (body.request(AccountFormat.MAX_ENVELOPE + 1)) {
                            status = 0; // no envelope is that long
                        }
                        else {
                            answer = body.readByteArray();
                        }
                    }
                } catch (IOException e) {
                    status = 0;
                }
                int code = status;
                byte[] complete = answer;
                String wait = response.header("Retry-After", "");
                loop.post(() -> {
                    if (wait.matches("[0-9]{1,6}")) {
                        reply.retryAfter(Integer.parseInt(wait));
                    }
                    reply.take(code, complete);
                }, 0);
            }
        });
    }

    @Override
    public Closeable listen(byte[] secret, Function<byte[], byte[]> answer, Runnable listening) {
        return new MailboxListener(address, internet, loop, secret, answer, listening);
    }

    static HttpUrl topicUrl(HttpUrl address, String topic) {
        return address.newBuilder().addPathSegment("v1").addPathSegment(topic).build();
    }
}
