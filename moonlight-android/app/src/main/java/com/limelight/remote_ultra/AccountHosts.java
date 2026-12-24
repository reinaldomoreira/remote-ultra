package com.limelight.remote_ultra;

import android.content.Context;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.util.Base64;

import com.limelight.BuildConfig;
import com.limelight.binding.PlatformBinding;
import com.limelight.computers.ComputerManagerService;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.ComputerDetails.AddressTuple;
import com.limelight.nvstream.http.LimelightCryptoProvider;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.jni.MoonBridge;
import com.limelight.preferences.PreferenceConfiguration;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.security.cert.CertificateEncodingException;
import java.security.cert.CertificateException;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.Consumer;

import okhttp3.HttpUrl;
import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.Response;

/** The account of this app, and what connects it to the list of computers. */
public final class AccountHosts {
    static final long LIST_STACK = 8 << 20; // as the main thread's: a list may have 1024 levels
    private static final long PROBE_MS = 10_000;
    private static final int MAX_INFO = 1 << 16;

    // Apart, so that computers that answer slowly don't hold up what is known of the others
    private static final ExecutorService ENTRIES = threads(1, 0), PROBES = threads(8, 0);

    private static Account account; // main thread
    private static volatile Account.Loop loop; // null until there is an account
    private static volatile ComputerManagerService service;

    private static final class MainLoop implements Account.Loop {
        private final Handler handler = new Handler(Looper.getMainLooper());
        private final ExecutorService worker = threads(1, LIST_STACK);

        @Override
        public void post(Runnable task, long delayMs) {
            handler.postDelayed(task, delayMs);
        }

        @Override
        public void inBackground(Runnable work) {
            worker.execute(work);
        }
    }

    private AccountHosts() {}

    /** stackBytes: 0 for the usual size. */
    static ExecutorService threads(int count, long stackBytes) {
        return Executors.newFixedThreadPool(count, work -> {
            Thread thread = new Thread(null, work, "Account", stackBytes);
            thread.setDaemon(true);
            return thread;
        });
    }

    /** On the main thread, like everything of the account. */
    static Account account(Context anyContext) {
        if (account == null) {
            Context context = anyContext.getApplicationContext();
            LimelightCryptoProvider identity = PlatformBinding.getCryptoProvider(context);
            Account.Loop main = new MainLoop();
            account = new Account(new Account.Config(
                    mailbox(context, main),
                    () -> encoded(identity.getClientCertificate()), nameOf(context), () -> isPortuguese(context), () -> Internet.allowed(context),
                    (certificate, name, addresses, pinned) -> ENTRIES.execute(() -> {
                        Boolean result = add(certificate, name, addresses, identity, reached -> {});
                        main.post(() -> pinned.accept(result), 0);
                    }),
                    new AccountFile(context.getNoBackupFilesDir()),
                    () -> System.currentTimeMillis() / 1000, () -> SystemClock.elapsedRealtime() / 1000, main));
            loop = account.available() ? main : null;
        }
        return account;
    }

    /** Null while this product has none. */
    private static MailboxClient mailbox(Context context, Account.Loop main) {
        HttpUrl address = MailboxClient.address(BuildConfig.MAILBOX);
        return address == null ? null : new MailboxClient(address, () -> Internet.allowed(context), main);
    }

    static boolean hasInvitations() {
        return !BuildConfig.INVITE_PAGE.isEmpty() && MailboxClient.address(BuildConfig.MAILBOX) != null;
    }

    /** On the main thread, and only if there are invitations. code: of the link. */
    static Invite invite(Context anyContext, byte[] code) {
        Context context = anyContext.getApplicationContext();
        LimelightCryptoProvider identity = PlatformBinding.getCryptoProvider(context);
        Account.Loop main = new MainLoop();
        return new Invite(code, new Invite.Config(mailbox(context, main), () -> encoded(identity.getClientCertificate()), nameOf(context),
                () -> Internet.allowed(context),
                (certificate, name, addresses, result) -> ENTRIES.execute(() -> {
                    Consumer<String> tell = outcome -> main.post(() -> result.accept(outcome), 0);
                    Boolean pinned = add(certificate, name, addresses, identity, reached -> tell.accept(reached ? "reached" : "unreachable"));
                    if (!Boolean.TRUE.equals(pinned)) {
                        tell.accept(pinned == null ? "not_saved" : "other_certificate");
                    }
                }),
                () -> SystemClock.elapsedRealtime() / 1000, main));
    }

    // For ComputerManagerService

    public static void started(ComputerManagerService running) {
        service = running;
        account(running);
    }

    public static void stopped(ComputerManagerService ended) {
        if (service == ended) {
            service = null;
        }
    }

    /** The person looks at the computers. From any thread. */
    public static void opened() {
        Account.Loop main = loop;
        if (main != null) {
            main.post(() -> account.refresh(), 0);
        }
    }

    /** From any thread. */
    public static void unreachable(ComputerDetails computer) {
        Account.Loop main = loop;
        X509Certificate certificate = computer.serverCert;
        if (main != null && certificate != null) {
            main.post(() -> account.hostUnreachable(encoded(certificate)), 0);
        }
    }

    // Rules for one computer, called while nothing else changes it

    /** The certificate that a computer was paired with is never replaced from the list. True if this changed the computer. */
    static boolean pin(ComputerDetails computer, X509Certificate certificate) {
        if (computer.serverCert != null) {
            return false;
        }
        computer.serverCert = certificate;
        return true;
    }

    /** found: it answered there with its certificate. given: what the computer said of itself. True if this changed the computer. */
    static boolean use(ComputerDetails computer, AddressTuple found, List<AddressTuple> given) {
        if (computer.state == ComputerDetails.State.ONLINE || found.equals(computer.localAddress) || found.equals(computer.manualAddress) ||
                found.equals(computer.remoteAddress) || found.equals(computer.ipv6Address) || found.equals(computer.accountAddress)) {
            return false;
        }
        if (computer.manualAddress == null || given.contains(computer.manualAddress)) {
            computer.manualAddress = found;
        }
        else { // the person typed that one, and the others are for the networks that they are named after
            computer.accountAddress = found;
        }
        return true;
    }

    static ComputerDetails computer(String serverId, String name, X509Certificate certificate, List<AddressTuple> addresses) {
        ComputerDetails computer = new ComputerDetails();
        computer.uuid = computer.serverId = serverId;
        computer.name = name;
        computer.serverCert = certificate;
        computer.manualAddress = addresses.get(0);
        computer.externalPort = addresses.get(0).port;
        return computer;
    }

    /** As Account.Hosts says. reached: called once, on any thread, if this gives true: whether an address answered. */
    private static Boolean add(byte[] der, String name, List<AccountFormat.Address> addresses, LimelightCryptoProvider identity, Consumer<Boolean> reached) {
        ComputerManagerService running = service;
        if (running == null) {
            return null;
        }
        X509Certificate certificate;
        try {
            certificate = (X509Certificate) CertificateFactory.getInstance("X.509").generateCertificate(new ByteArrayInputStream(der));
        } catch (CertificateException e) {
            return false;
        }
        MoonBridge.ServerIdentityResult id = MoonBridge.computeServerIdentityFromCert(
                "-----BEGIN CERTIFICATE-----\n" + Base64.encodeToString(der, Base64.DEFAULT) + "-----END CERTIFICATE-----\n", null, 0);
        if (id == null || id.status != MoonBridge.LI_SID_OK || id.serverId == null || id.serverId.isEmpty() ||
                ComputerDetails.isCaTrustedServerId(id.serverId)) {
            return false;
        }

        List<AddressTuple> given = new ArrayList<>();
        for (AccountFormat.Address address : addresses) {
            given.add(new AddressTuple(address.ip(), address.port()));
        }
        ComputerDetails host = computer(id.serverId, name, certificate, given);
        ComputerDetails known = running.changeComputer(host, true, computer -> pin(computer, certificate));
        if (known == null) {
            return null;
        }
        if (!certificate.equals(known.serverCert)) {
            return false;
        }

        // More addresses than a computer has places for: the first that answers with this certificate becomes its address
        AtomicBoolean found = new AtomicBoolean();
        AtomicInteger left = new AtomicInteger(given.size());
        for (AddressTuple address : given) {
            PROBES.execute(() -> {
                boolean online = found.get() || known.state == ComputerDetails.State.ONLINE;
                if ((online || answers(address, certificate, identity, PROBE_MS)) && found.compareAndSet(false, true)) {
                    if (!online) { // otherwise nobody has looked whether it is at this address
                        running.changeComputer(host, false, computer -> use(computer, address, given));
                    }
                    reached.accept(true);
                }
                if (left.decrementAndGet() == 0 && !found.get()) {
                    reached.accept(false);
                }
            });
        }
        return true;
    }

    /** Whether the computer with this certificate is there. Within limitMs in all, however slowly it answers. */
    static boolean answers(AddressTuple address, X509Certificate certificate, LimelightCryptoProvider identity, long limitMs) {
        long end = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(limitMs);
        try {
            NvHTTP http = new NvHTTP(address, 0, null, certificate, identity);
            OkHttpClient client = http.getPinnedClient();
            HttpUrl.Builder url = new HttpUrl.Builder().host(address.address).addPathSegment("serverinfo");
            try (Response info = get(client, url.scheme("http").port(address.port).build(), end)) {
                if (!info.isSuccessful()) {
                    return false;
                }
                url.port(http.getHttpsPort(info.peekBody(MAX_INFO).string()));
            }
            try (Response proof = get(client, url.scheme("https").build(), end)) {
                return proof.code() == 200 || proof.code() == 401; // that it refuses this phone is for the next poll to tell
            }
        } catch (IOException | IllegalArgumentException e) {
            return false;
        }
    }

    private static Response get(OkHttpClient client, HttpUrl url, long end) throws IOException {
        long leftMs = TimeUnit.NANOSECONDS.toMillis(end - System.nanoTime());
        return client.newBuilder().callTimeout(Math.max(leftMs, 1), TimeUnit.MILLISECONDS).build()
                .newCall(new Request.Builder().url(url).build()).execute();
    }

    private static byte[] encoded(X509Certificate certificate) {
        try {
            return certificate.getEncoded();
        } catch (CertificateEncodingException e) {
            throw new IllegalStateException(e); // it was read from these bytes
        }
    }

    /** As the person named the phone, if Android tells. */
    private static String nameOf(Context context) {
        String name = Settings.Global.getString(context.getContentResolver(), "device_name");
        return name == null || AccountFormat.fitName(name).equals("?") ? Build.MODEL : name;
    }

    private static boolean isPortuguese(Context context) {
        String language = PreferenceConfiguration.readPreferences(context).language;
        return (language.equals(PreferenceConfiguration.DEFAULT_LANGUAGE) ? Locale.getDefault().getLanguage() : language).startsWith("pt");
    }
}
