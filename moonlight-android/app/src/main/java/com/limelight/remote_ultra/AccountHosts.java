package com.limelight.remote_ultra;

import android.app.ActivityManager;
import android.app.ActivityManager.RunningAppProcessInfo;
import android.content.Context;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.util.Base64;
import android.widget.Toast;

import com.limelight.BuildConfig;
import com.limelight.R;
import com.limelight.binding.PlatformBinding;
import com.limelight.computers.ComputerManagerService;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.ComputerDetails.AddressTuple;
import com.limelight.nvstream.http.LimelightCryptoProvider;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.jni.MoonBridge;
import com.limelight.preferences.PreferenceConfiguration;

import java.io.BufferedReader;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.security.cert.CertificateEncodingException;
import java.security.cert.CertificateException;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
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

    private static final HttpUrl MAILBOX = MailboxClient.address(BuildConfig.DEBUG, AccountHosts::testMailbox, BuildConfig.MAILBOX);

    private static final Map<X509Certificate, Tunnel> TUNNELS = new ConcurrentHashMap<>();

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
        return Executors.newFixedThreadPool(count, work -> daemon(work, stackBytes));
    }

    static Thread daemon(Runnable work, long stackBytes) {
        Thread thread = new Thread(null, work, "Account", stackBytes);
        thread.setDaemon(true);
        return thread;
    }

    /** What the account does to the list of computers. */
    private record Hosts(Context context, LimelightCryptoProvider identity, Account.Loop main) implements Account.Hosts {
        @Override
        public void add(byte[] certificate, String name, List<AccountFormat.Address> addresses, Consumer<Boolean> pinned) {
            ENTRIES.execute(() -> {
                Boolean result = AccountHosts.add(certificate, name, addresses, identity, reached -> {
                    if (!reached) {
                        main.post(() -> account.addressesFailed(certificate), 0);
                    }
                });
                main.post(() -> pinned.accept(result), 0);
            });
        }

        @Override
        public boolean isMissed(byte[] certificate) {
            return missed(decoded(certificate)) != null;
        }

        @Override
        public boolean tunnel(byte[] certificate, Account.TunnelListener listener) {
            return openTunnel(context, main, certificate, listener);
        }

        @Override
        public void closeTunnels() {
            TUNNELS.values().forEach(Tunnel::cancel);
        }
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
                    new Hosts(context, identity, main),
                    new AccountFile(context.getNoBackupFilesDir()),
                    () -> System.currentTimeMillis() / 1000, () -> SystemClock.elapsedRealtime() / 1000, main));
            loop = account.available() ? main : null;
        }
        return account;
    }

    /** Null while this product has none. */
    private static MailboxClient mailbox(Context context, Account.Loop main) {
        return MAILBOX == null ? null : new MailboxClient(MAILBOX, () -> Internet.allowed(context), main);
    }

    /** What a test set with `adb shell setprop`, or empty. */
    private static String testMailbox() {
        try (BufferedReader property = new BufferedReader(new InputStreamReader(
                new ProcessBuilder("getprop", "debug.remote_ultra.mailbox").start().getInputStream()))) {
            String value = property.readLine();
            return value == null ? "" : value;
        } catch (IOException e) {
            return "";
        }
    }

    static boolean hasInvitations() {
        return !BuildConfig.INVITE_PAGE.isEmpty() && MAILBOX != null;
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
        TUNNELS.forEach((certificate, tunnel) -> { // the new service read its computers from the disk
            if (tunnel.address() != null) {
                setAddress(certificate, null, tunnel.address());
            }
        });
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

    // Tunnels

    private static boolean openTunnel(Context context, Account.Loop main, byte[] der, Account.TunnelListener listener) {
        X509Certificate certificate = decoded(der);
        boolean test = !MAILBOX.isHttps(); // then nothing outside of this device may be asked
        if ((BuildConfig.STUN.isEmpty() && !test)) {
            return false;
        }
        ComputerDetails computer = missed(certificate);
        if (computer == null) {
            return false;
        }
        String name = computer.name;
        Tunnel tunnel = new Tunnel(new Tunnel.Library(), BuildConfig.STUN, test, new Tunnel.Owner() {
            @Override
            public boolean wanted() {
                return isVisible();
            }

            @Override
            public void ready(Tunnel tunnel) {
                main.post(() -> listener.ready(tunnel), 0);
            }

            @Override
            public void opened(AddressTuple address) {
                setAddress(certificate, null, address);
                main.post(listener::opened, 0);
            }

            @Override
            public void ended(Tunnel tunnel, boolean noPath) {
                TUNNELS.remove(certificate, tunnel);
                if (tunnel.address() != null) {
                    setAddress(certificate, tunnel.address(), null);
                }
                main.post(listener::ended, 0);
                if (noPath && isVisible()) {
                    main.post(() -> Toast.makeText(context, context.getString(R.string.remote_ultra_tunnel_no_path, name), Toast.LENGTH_LONG).show(), 0);
                }
            }
        });
        Tunnel old = TUNNELS.put(certificate, tunnel);
        if (old != null) {
            old.cancel(); // the computer doesn't answer through it
        }
        daemon(tunnel, 0).start();
        return true;
    }

    /** The computer, if it is offline while the person sees the app. */
    private static ComputerDetails missed(X509Certificate certificate) {
        ComputerManagerService running = service;
        if (running == null || certificate == null || !isVisible()) {
            return null;
        }
        ComputerDetails computer = running.changeComputer(withCertificate(certificate), false, known -> false);
        return computer != null && computer.state == ComputerDetails.State.OFFLINE ? computer : null;
    }

    /** Whether the person sees the app, as a list of computers or a stream. */
    private static boolean isVisible() {
        RunningAppProcessInfo process = new RunningAppProcessInfo();
        ActivityManager.getMyMemoryState(process);
        return process.importance <= RunningAppProcessInfo.IMPORTANCE_VISIBLE;
    }

    private static ComputerDetails withCertificate(X509Certificate certificate) {
        ComputerDetails computer = new ComputerDetails();
        computer.serverCert = certificate;
        return computer;
    }

    /** before: null for any. The address is not saved, and the next poll finds the computer there. */
    private static void setAddress(X509Certificate certificate, AddressTuple before, AddressTuple after) {
        ComputerManagerService running = service;
        if (running != null) {
            running.changeComputer(withCertificate(certificate), false, computer -> {
                if (before == null || before.equals(computer.accountAddress)) {
                    computer.accountAddress = after;
                }
                return false; // nothing to save
            });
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
        X509Certificate certificate = decoded(der);
        if (certificate == null) {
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

    /** Null if it is none. */
    private static X509Certificate decoded(byte[] der) {
        try {
            return (X509Certificate) CertificateFactory.getInstance("X.509").generateCertificate(new ByteArrayInputStream(der));
        } catch (CertificateException e) {
            return null;
        }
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
