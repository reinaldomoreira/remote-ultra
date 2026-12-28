package com.limelight.remote_ultra;

import com.limelight.LimeLog;
import com.limelight.nvstream.http.ComputerDetails.AddressTuple;
import com.limelight.remote_ultra.AccountFormat.Address;

import java.net.InetAddress;
import java.net.UnknownHostException;
import java.util.ArrayList;
import java.util.List;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;

/**
 * A connection to a computer of the account whose router opens no port: docs/account-format.md, section 11. Everything of one
 * tunnel happens on its own thread, which ends with it.
 */
public class Tunnel implements Account.Offer, Runnable {
    private static final String LOCAL = "127.0.0.1";
    static final int OPEN = 2, ENDED = 3; // of the library's State
    static final int NO_PATH = 1; // of its End

    private static final long START_MS = 45_000; // for the answer of the other computer: twice the limit of a request to the mailbox
    private static final long OPENING_CHECK_MS = 250, OPEN_CHECK_MS = 1000;
    private static final long LOOKUP_MS = 1000;

    private static final Set<AddressTuple> OPENED = ConcurrentHashMap.newKeySet();

    /** tunnel/tunnel.h. All on one thread; tunnel: what create() gave. */
    interface Engine {
        /** 0 if it fails. */
        long create(String[] stunIps, int[] stunPorts, boolean test);

        /** "ip port" of each. Waits for up to a second. */
        String[] candidates(long tunnel);

        /** In the order of the library's Service. */
        int[] ports(long tunnel);

        void start(long tunnel, byte[] send, byte[] receive, String[] peerIps, int[] peerPorts);

        /** State | End << 8 */
        int state(long tunnel);

        void close(long tunnel);
    }

    /** In jni/remote_ultra/tunnel_jni.cpp. */
    static final class Library implements Engine {
        static {
            System.loadLibrary("moonlight-core");
        }

        @Override
        public native long create(String[] stunIps, int[] stunPorts, boolean test);

        @Override
        public native String[] candidates(long tunnel);

        @Override
        public native int[] ports(long tunnel);

        @Override
        public native void start(long tunnel, byte[] send, byte[] receive, String[] peerIps, int[] peerPorts);

        @Override
        public native int state(long tunnel);

        @Override
        public native void close(long tunnel);
    }

    /** All on the thread of the tunnel. */
    interface Owner {
        /** Whether somebody may still use it. */
        boolean wanted();

        /** The other computer can be asked now. */
        void ready(Tunnel tunnel);

        /** The computer answers at this address of the phone. */
        void opened(AddressTuple address);

        /** noPath: both computers tried, and the networks let nothing through. */
        void ended(Tunnel tunnel, boolean noPath);
    }

    private final Engine engine;
    private final String stun;
    private final boolean test;
    private final Owner owner;

    private List<Address> candidates;
    private int[] ports;
    private volatile AddressTuple address;

    private boolean cancelled; // this and the next ones: synchronized
    private byte[] send, receive;
    private List<Address> peer;

    /** stun: "name:port". test: it stays on this device and asks no STUN server. */
    Tunnel(Engine engine, String stun, boolean test, Owner owner) {
        this.engine = engine;
        this.stun = stun;
        this.test = test;
        this.owner = owner;
    }

    /** Whether this address of the phone leads through a tunnel. */
    public static boolean owns(AddressTuple address) {
        return OPENED.contains(address);
    }

    /** Null if it has not opened. */
    AddressTuple address() {
        return address;
    }

    @Override
    public List<Address> candidates() {
        return candidates;
    }

    @Override
    public int[] ports() {
        return ports;
    }

    @Override
    public synchronized void start(byte[] send, byte[] receive, List<Address> peer) {
        if (cancelled) {
            AccountCrypto.erase(send);
            AccountCrypto.erase(receive);
            return;
        }
        this.send = send;
        this.receive = receive;
        this.peer = peer;
        notifyAll();
    }

    @Override
    public synchronized void cancel() {
        cancelled = true;
        notifyAll();
    }

    @Override
    public void run() {
        long tunnel = 0;
        boolean noPath = false;
        try {
            List<InetAddress> servers = test ? new ArrayList<>() : lookup();
            if (servers.isEmpty() && !test) {
                return; // the phone has no internet
            }
            int port = test ? 0 : Integer.parseInt(stun.substring(stun.lastIndexOf(':') + 1));
            tunnel = engine.create(servers.stream().map(InetAddress::getHostAddress).toArray(String[]::new),
                    servers.stream().mapToInt(server -> port).toArray(), test);
            if (tunnel == 0) {
                LimeLog.warning("Unable to make a tunnel");
                return;
            }
            ports = engine.ports(tunnel);
            candidates = new ArrayList<>();
            for (String candidate : engine.candidates(tunnel)) {
                String[] parts = candidate.split(" ");
                candidates.add(new Address(parts[0], Integer.parseInt(parts[1])));
            }
            if (candidates.isEmpty()) {
                LimeLog.warning("No answer from the STUN server");
                return; // it says nothing about the network of the other computer
            }
            owner.ready(this);
            if (!begin(tunnel)) {
                return;
            }

            while (!isCancelled() && owner.wanted()) {
                int now = engine.state(tunnel), state = now & 0xff;
                if (state == ENDED) {
                    LimeLog.info("Tunnel ended: " + (now >> 8));
                    noPath = now >> 8 == NO_PATH;
                    return;
                }
                if (state == OPEN && address == null) {
                    address = new AddressTuple(LOCAL, ports[0]);
                    OPENED.add(address);
                    owner.opened(address);
                }
                pause(address == null ? OPENING_CHECK_MS : OPEN_CHECK_MS);
            }
        } finally {
            cancel(); // what comes now is erased
            eraseKeys();
            if (tunnel != 0) {
                engine.close(tunnel);
            }
            if (address != null) {
                OPENED.remove(address);
            }
            owner.ended(this, noPath);
        }
    }

    /** False if the other computer offers none. */
    private synchronized boolean begin(long tunnel) {
        long end = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(START_MS), left = START_MS;
        while (send == null && !cancelled && left > 0) {
            pause(left);
            left = TimeUnit.NANOSECONDS.toMillis(end - System.nanoTime());
        }
        if (send == null || cancelled) {
            return false;
        }
        engine.start(tunnel, send, receive, peer.stream().map(Address::ip).toArray(String[]::new), peer.stream().mapToInt(Address::port).toArray());
        eraseKeys();
        return true;
    }

    private synchronized boolean isCancelled() {
        return cancelled;
    }

    private synchronized void eraseKeys() {
        AccountCrypto.erase(send);
        AccountCrypto.erase(receive);
    }

    /** Less if something happens to it. */
    synchronized void pause(long ms) {
        try {
            if (!cancelled) {
                wait(ms);
            }
        } catch (InterruptedException e) {
            cancelled = true;
        }
    }

    /** At most one address of the server for each family. */
    private List<InetAddress> lookup() {
        FutureTask<InetAddress[]> task = new FutureTask<>(() -> InetAddress.getAllByName(stun.substring(0, stun.lastIndexOf(':'))));
        AccountHosts.daemon(task, 0).start();
        List<InetAddress> found = new ArrayList<>();
        try {
            for (InetAddress address : task.get(LOOKUP_MS, TimeUnit.MILLISECONDS)) {
                if (AccountFormat.isPublic(address) && found.stream().noneMatch(other -> other.getClass() == address.getClass())) {
                    found.add(address);
                }
            }
        } catch (ExecutionException | TimeoutException | InterruptedException e) {
            LimeLog.warning("Unable to find the STUN server");
        }
        return found;
    }
}
