package com.limelight.remote_ultra;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.junit.rules.Timeout;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.util.concurrent.Callable;
import java.util.concurrent.CompletableFuture;
import java.util.function.Consumer;
import java.util.function.Function;
import java.util.function.Predicate;

import okhttp3.HttpUrl;

/** Two clients that meet through the real mailbox, on this computer. */
public class AccountMailboxTest {
    @Rule
    public final Timeout timeout = Timeout.seconds(120);
    @Rule
    public final TemporaryFolder folder = new TemporaryFolder();

    private final MailboxClientTest.ThreadLoop loop = new MailboxClientTest.ThreadLoop();
    private Process mailbox;
    private HttpUrl address;

    @Before
    public void startMailbox() throws IOException {
        mailbox = new ProcessBuilder("node", "../../mailbox/node.mjs", "--port", "0").redirectError(ProcessBuilder.Redirect.INHERIT).start();
        String line = new BufferedReader(new InputStreamReader(mailbox.getInputStream())).readLine();
        address = HttpUrl.get(line.substring("listening on ".length()));
    }

    @After
    public void end() {
        mailbox.destroyForcibly();
        loop.end();
    }

    private final class Client implements Account.Listener {
        final AccountFile file;
        final Account account;
        private Predicate<Account> until;
        private CompletableFuture<Void> reached;

        Client(String name) throws Exception {
            file = new AccountFile(folder.newFolder(name));
            byte[] certificate = AccountFormat.readBase64(AccountTest.certificateOf(name), 2048);
            account = on(() -> new Account(new Account.Config(new MailboxClient(address, () -> true, loop), () -> certificate, name, () -> true, () -> true,
                    (der, host, addresses, pinned) -> loop.post(() -> pinned.accept(true), 0), file, () -> System.currentTimeMillis() / 1000, () -> System.nanoTime() / 1_000_000_000, loop)));
            on(() -> {
                account.listen(this);
                return null;
            });
        }

        @Override
        public void changed() {
            if (until != null && until.test(account)) {
                until = null;
                reached.complete(null);
            }
        }

        @Override
        public void finished(String code) {
            changed();
        }

        @Override
        public void removed() {}

        <T> T on(Callable<T> work) throws Exception {
            CompletableFuture<T> result = new CompletableFuture<>();
            loop.post(() -> {
                try {
                    result.complete(work.call());
                } catch (Throwable e) {
                    result.completeExceptionally(e);
                }
            }, 0);
            return result.get();
        }

        <T> T get(Function<Account, T> what) throws Exception {
            return on(() -> what.apply(account));
        }

        void does(Consumer<Account> method, Predicate<Account> until) throws Exception {
            reached = new CompletableFuture<>();
            on(() -> {
                this.until = until;
                method.accept(account);
                changed();
                return null;
            });
            reached.get();
        }
    }

    @Test
    public void secondPhone_joinsThroughTheRealMailbox() throws Exception {
        Client first = new Client("laptop"), second = new Client("phone");
        first.does(Account::create, account -> "".equals(account.outcome()));
        String words = first.get(account -> account.sheet().words());
        first.does(Account::showCode, account -> account.join().state.equals("code"));
        String code = first.get(account -> account.join().code);

        second.does(account -> account.enterCode(code), account -> account.join().state.equals("compare"));
        first.does(account -> {}, account -> account.join().state.equals("compare"));
        String digits = first.get(account -> account.join().digits), theirDigits = second.get(account -> account.join().digits);
        assertEquals(digits, theirDigits);
        first.does(account -> account.approve(words), account -> account.join().state.equals("approved"));
        second.does(Account::confirmDigits, account -> account.join().state.equals("joined"));

        String state = second.get(Account::state);
        assertEquals("member", state);
        assertArrayEquals(AccountFormat.readSigned(Json.parse(first.file.read())).list(), AccountFormat.readSigned(Json.parse(second.file.read())).list());
        first.does(Account::cancelJoin, account -> account.join().state.isEmpty());
        Client third = new Client("tablet");
        third.does(account -> account.enterCode(code), account -> account.join().state.equals("failed"));
        String reason = third.get(account -> account.join().reason);
        assertEquals("nobody", reason);
    }
}
